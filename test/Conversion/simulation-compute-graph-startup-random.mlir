// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// The last assignment starts first, because the others read what it writes
// (IEEE 1800-2023 4.9.1). Every process still takes its seed in the order of
// the design (18.14.1): the reservations stay, and an assignment that draws
// finds its own again at the new place. The one that does not draw needs none.

// CHECK-LABEL: simulation.func @root(
// CHECK: simulation.random.reserve_source %{{.*}} <{source = 2 : i64}>
// CHECK-NEXT: simulation.random.initialization_leave
// CHECK-NEXT: simulation.random.initialization_enter
// CHECK-NEXT: simulation.random.reserve_source %{{.*}} <{source = 3 : i64}>
// CHECK-NEXT: simulation.random.initialization_leave
// CHECK-NEXT: simulation.random.initialization_enter
// CHECK-NEXT: simulation.random.reserve_source %{{.*}} <{source = 4 : i64}>
// CHECK-NEXT: %[[SOURCE:.*]] = simulation.random.initialization_enter %{{.*}} <{scope = 1 : i64}>
// CHECK-NEXT: simulation.random.reserve_source %{{.*}} <{source = 4 : i64}>
// CHECK-NEXT: simulation.spawn @source(
// CHECK-NEXT: simulation.random.initialization_leave %{{.*}}, %[[SOURCE]]
// CHECK-NEXT: %[[DRAWS:.*]] = simulation.random.initialization_enter %{{.*}} <{scope = 1 : i64}>
// CHECK-NEXT: simulation.random.reserve_source %{{.*}} <{source = 2 : i64}>
// CHECK-NEXT: simulation.spawn @draws(
// CHECK-NEXT: simulation.random.initialization_leave %{{.*}}, %[[DRAWS]]
// CHECK-NEXT: simulation.spawn @copies(
// CHECK-NEXT: simulation.random.initialization_leave
// CHECK-NEXT: simulation.return
!ctx = !simulation.context
!word = !simulation.ref<i64>
module {
  simulation.design @startup {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i64 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : i64 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "draws"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "copies"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "source"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !word
      %b = simulation.context.storage %ctx[1] : !word
      %c = simulation.context.storage %ctx[2] : !word
      %s0 = simulation.random.initialization_enter %ctx <{scope = 1 : i64}> : (!ctx) -> i64
      simulation.random.reserve_source %ctx <{source = 2 : i64}> : (!ctx) -> ()
      simulation.spawn @draws(%ctx, %a, %b) : !ctx, !word, !word -> !simulation.process
      simulation.random.initialization_leave %ctx, %s0 : (!ctx, i64) -> ()
      %s1 = simulation.random.initialization_enter %ctx <{scope = 1 : i64}> : (!ctx) -> i64
      simulation.random.reserve_source %ctx <{source = 3 : i64}> : (!ctx) -> ()
      simulation.spawn @copies(%ctx, %a, %c) : !ctx, !word, !word -> !simulation.process
      simulation.random.initialization_leave %ctx, %s1 : (!ctx, i64) -> ()
      %s2 = simulation.random.initialization_enter %ctx <{scope = 1 : i64}> : (!ctx) -> i64
      simulation.random.reserve_source %ctx <{source = 4 : i64}> : (!ctx) -> ()
      simulation.spawn @source(%ctx, %a) : !ctx, !word -> !simulation.process
      simulation.random.initialization_leave %ctx, %s2 : (!ctx, i64) -> ()
      simulation.return
    }
    simulation.func @draws(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %a: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^run
    ^run:
      %value = simulation.ref.load %a : !word -> i64
      %random = simulation.random.next %ctx : (!ctx) -> i64
      %sum = arith.addi %value, %random : i64
      simulation.ref.store %sum to %b : i64, !word
      simulation.suspend.change %a to ^run : !word
    }
    simulation.func @copies(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %a: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %c: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^run
    ^run:
      %value = simulation.ref.load %a : !word -> i64
      simulation.ref.store %value to %c : i64, !word
      simulation.suspend.change %a to ^run : !word
    }
    simulation.func @source(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %a: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      %random = simulation.random.next %ctx : (!ctx) -> i64
      simulation.ref.store %random to %a : i64, !word
      simulation.return
    }
  }
}
