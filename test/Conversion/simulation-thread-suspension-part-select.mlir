// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// IEEE 1800-2023 10.4.2, 11.5.1: a part-select that is used again after a
// delay is selected again there, from the element and the index that cross the
// delay. The saved handle of the selection itself would only have the bounds
// of the whole array, so a store would reach the elements next to it.

!array = !simulation.unpacked_array<0 : 2 x i8>

// CHECK-LABEL: simulation.func private @again(
// CHECK: %[[ELEMENT:.*]] = simulation.ref.array_element
// CHECK: %[[PART:.*]] = simulation.ref.dyn_extract %[[ELEMENT]] from %[[LOW:.*]] :
// CHECK-NEXT: simulation.nba.enqueue %{{.*}} to %[[PART]]
// CHECK: simulation.suspend.delay
// CHECK-NOT: simulation.ref<i7>
// CHECK: ^{{.*}}(
// CHECK: %[[AGAIN:.*]] = simulation.ref.dyn_extract %{{.*}} from %{{.*}} :
// CHECK-NEXT: simulation.nba.enqueue %{{.*}} to %[[AGAIN]]

// A selection from a selection is rebuilt as a whole.
// CHECK-LABEL: simulation.func private @chain(
// CHECK: simulation.suspend.delay
// CHECK-NOT: simulation.ref<i5>
// CHECK-NOT: simulation.ref<i7>
// CHECK: ^{{.*}}(
// CHECK: %[[OUTER:.*]] = simulation.ref.dyn_extract %{{.*}} from %{{.*}} : {{.*}} -> !simulation.ref<i7>
// CHECK-NEXT: %[[INNER:.*]] = simulation.ref.dyn_extract %[[OUTER]] from %{{.*}} : {{.*}} -> !simulation.ref<i5>
// CHECK-NEXT: simulation.nba.enqueue %{{.*}} to %[[INNER]]
module {
  simulation.design @part_select_suspension {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.again"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.chain"
    simulation.func private @again(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!array> {simulation.capture_kind = 1 : i32}, %n: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %ones = arith.constant -1 : i7
      %delay = simulation.time.constant 1
      %i = simulation.ref.load %n : !simulation.ref<i32> -> i32
      %element = simulation.ref.array_element %v[%i] : (!simulation.ref<!array>, i32) -> !simulation.ref<i8>
      %part = simulation.ref.dyn_extract %element from %i : (!simulation.ref<i8>, i32) -> !simulation.ref<i7>
      simulation.nba.enqueue %ones to %part : (i7, !simulation.ref<i7>) -> ()
      simulation.suspend.delay %delay to ^after
    ^after:
      simulation.nba.enqueue %ones to %part : (i7, !simulation.ref<i7>) -> ()
      simulation.return
    }

    simulation.func private @chain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!array> {simulation.capture_kind = 1 : i32}, %n: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %ones = arith.constant -1 : i5
      %delay = simulation.time.constant 1
      %i = simulation.ref.load %n : !simulation.ref<i32> -> i32
      %element = simulation.ref.array_element %v[%i] : (!simulation.ref<!array>, i32) -> !simulation.ref<i8>
      %outer = simulation.ref.dyn_extract %element from %i : (!simulation.ref<i8>, i32) -> !simulation.ref<i7>
      %inner = simulation.ref.dyn_extract %outer from %i : (!simulation.ref<i7>, i32) -> !simulation.ref<i5>
      simulation.suspend.delay %delay to ^after
    ^after:
      simulation.nba.enqueue %ones to %inner : (i5, !simulation.ref<i5>) -> ()
      simulation.return
    }
  }
}
