// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-instrument-reference-lifetimes)))' | FileCheck %s

// An automatic array lives as long as a reference to one of its elements
// (IEEE 1800-2023 6.21, 7.8.7, 13.5.2).

!ctx = !simulation.context
!assoc = !simulation.assoc_array<i32, i32, true, false>
module {
  simulation.design @element {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "element.see"
    simulation.code_unit.decl 2 in 0 function hierarchy "element.get"
    simulation.func @see(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %v: !simulation.argument_ref<i32> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
    // CHECK-LABEL: simulation.func @get(
    // CHECK: %[[OWNER:.+]] = simulation.ref.alloc
    // CHECK-NOT: simulation.ref.release_owner
    // CHECK: simulation.call @see(
    // CHECK-NOT: simulation.call
    // CHECK: simulation.ref.release_owner
    // CHECK-NOT: simulation.ref.release_owner
    // CHECK: simulation.func
    simulation.func @get(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %map: !assoc {simulation.capture_kind = 1 : i32}, %key: i32 {simulation.capture_kind = 1 : i32}, %more: i1 {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %own = simulation.ref.alloc %map : !assoc -> !simulation.ref<!assoc>
      %owner = simulation.argument_ref.from_ref %own : !simulation.ref<!assoc> -> !simulation.argument_ref<!assoc>
      %path = simulation.reference_path.assoc %ctx, %map[%key] watching %owner : (!ctx, !assoc, i32, !simulation.argument_ref<!assoc>) -> !simulation.reference_path<i32>
      cf.br ^use
    ^use:
      %v = simulation.argument_ref.from_path %path : !simulation.reference_path<i32> -> !simulation.argument_ref<i32>
      simulation.call @see(%ctx, %v) : (!ctx, !simulation.argument_ref<i32>) -> ()
      cf.br ^done
    ^done:
      simulation.return
    }
    simulation.code_unit.decl 3 in 0 function hierarchy "element.last"
    simulation.func @last(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      simulation.return
    }
  }
}
