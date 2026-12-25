// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(cse)))' | FileCheck %s

// The store may wake a covergroup that samples at once, so the coverage behind
// it is asked for again (IEEE 1800-2023 19.8, 19.9).

!c = !simulation.context
!r = !simulation.ref<i32>
simulation.design @coverage {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design
  simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
  // CHECK-LABEL: simulation.func @f(
  // CHECK: %[[A:.*]] = simulation.coverage.functional_get
  // CHECK-NEXT: simulation.ref.store
  // CHECK-NEXT: %[[B:.*]] = simulation.coverage.functional_get
  // CHECK-NEXT: simulation.return %[[A]], %[[B]]
  simulation.func @f(
      %ctx: !c {simulation.capture_kind = 0 : i32},
      %t: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
      %x: i32 {simulation.capture_kind = 2 : i32}) -> (f64, f64)
      <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
    %a = simulation.coverage.functional_get %ctx : !c -> f64
    simulation.ref.store %x to %t : i32, !r
    %b = simulation.coverage.functional_get %ctx : !c -> f64
    simulation.return %a, %b : f64, f64
  }
}
