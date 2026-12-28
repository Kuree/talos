// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-expand-managed-selects))' | FileCheck %s

// A process that selects a string branches on it, so its blocks change and the
// graph that names them is dropped. A function has no fragments and keeps its
// select, and so does an integer select.
// CHECK: simulation.design @process
// CHECK-NOT: compute_graph
// CHECK-LABEL: simulation.func @choose(
// CHECK: %[[INT:.*]] = arith.select %[[TEST:.*]], %{{.*}}, %{{.*}} : i32
// CHECK: cf.cond_br %[[TEST]], ^[[REST:.*]](%[[A:.*]] : !simulation.string), ^[[REST]](%[[B:.*]] : !simulation.string)
// CHECK: ^[[REST]](%[[TEXT:.*]]: !simulation.string):
// CHECK-NEXT: simulation.string.length %[[TEXT]]
// CHECK-LABEL: simulation.func @helper(
// CHECK: arith.select %{{.*}} : !simulation.string
module {
  simulation.design @process {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "choose"
    simulation.code_unit.decl 2 in 0 function hierarchy "helper"
    simulation.func @choose(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %n = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %test = simulation.ref.load %s : !simulation.ref<i1> -> i1
      %a = simulation.string.literal "a"
      %b = simulation.string.literal "bcd"
      %one = arith.constant 1 : i32
      %two = arith.constant 2 : i32
      %number = arith.select %test, %one, %two : i32
      %text = arith.select %test, %a, %b : !simulation.string
      %size = simulation.string.length %text : (!simulation.string) -> i64
      %length = arith.trunci %size : i64 to i32
      %sum = arith.addi %number, %length : i32
      simulation.ref.store %sum to %n : i32, !simulation.ref<i32>
      simulation.return
    }
    simulation.func @helper(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %test: i1 {simulation.capture_kind = 2 : i32}, %a: !simulation.string {simulation.capture_kind = 2 : i32}, %b: !simulation.string {simulation.capture_kind = 2 : i32}) -> !simulation.string
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %text = arith.select %test, %a, %b : !simulation.string
      simulation.return %text : !simulation.string
    }
  }
}

// -----

// Nothing to expand: the graph stays.
// CHECK: simulation.design @unchanged <{compute_graph =
module {
  simulation.design @unchanged {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "idle"
    simulation.func @idle(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
