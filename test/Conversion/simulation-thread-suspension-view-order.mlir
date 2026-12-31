// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// The views of a captured reference that are used again after a delay are made
// again there, in the order in which the process makes them. The generated
// code is the same in each run of the compiler.

// CHECK-LABEL: simulation.func private @views(
// CHECK-SAME: %[[SOURCE:[^ ]+]]: !simulation.ref<i8>
// CHECK: simulation.suspend.delay
// CHECK-NEXT: ^bb{{[0-9]+}}:
// CHECK-NEXT: %[[V0:.*]] = simulation.ref.extract %[[SOURCE]] from 0 {
// CHECK-NEXT: %[[V1:.*]] = simulation.ref.extract %[[SOURCE]] from 1 {
// CHECK-NEXT: %[[V2:.*]] = simulation.ref.extract %[[SOURCE]] from 2 {
// CHECK-NEXT: %[[V3:.*]] = simulation.ref.extract %[[SOURCE]] from 3 {
// CHECK-NEXT: %[[V4:.*]] = simulation.ref.extract %[[SOURCE]] from 4 {
// CHECK-NEXT: %[[V5:.*]] = simulation.ref.extract %[[SOURCE]] from 5 {
// CHECK-NEXT: %[[V6:.*]] = simulation.ref.extract %[[SOURCE]] from 6 {
// CHECK-NEXT: %[[V7:.*]] = simulation.ref.extract %[[SOURCE]] from 7 {
// CHECK-NEXT: simulation.suspend.any %[[V7]], %[[V6]], %[[V5]], %[[V4]], %[[V3]], %[[V2]], %[[V1]], %[[V0]] edges
module {
  simulation.design @thread_suspension_view_order {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.views"

    simulation.func private @views(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %source: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %v0 = simulation.ref.extract %source from 0 : !simulation.ref<i8> -> !simulation.ref<i1>
      %v1 = simulation.ref.extract %source from 1 : !simulation.ref<i8> -> !simulation.ref<i1>
      %v2 = simulation.ref.extract %source from 2 : !simulation.ref<i8> -> !simulation.ref<i1>
      %v3 = simulation.ref.extract %source from 3 : !simulation.ref<i8> -> !simulation.ref<i1>
      %v4 = simulation.ref.extract %source from 4 : !simulation.ref<i8> -> !simulation.ref<i1>
      %v5 = simulation.ref.extract %source from 5 : !simulation.ref<i8> -> !simulation.ref<i1>
      %v6 = simulation.ref.extract %source from 6 : !simulation.ref<i8> -> !simulation.ref<i1>
      %v7 = simulation.ref.extract %source from 7 : !simulation.ref<i8> -> !simulation.ref<i1>
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume
    ^resume:
      simulation.suspend.any %v7, %v6, %v5, %v4, %v3, %v2, %v1, %v0
          edges [0, 0, 0, 0, 0, 0, 0, 0] to ^wait
          : !simulation.ref<i1>, !simulation.ref<i1>, !simulation.ref<i1>,
            !simulation.ref<i1>, !simulation.ref<i1>, !simulation.ref<i1>,
            !simulation.ref<i1>, !simulation.ref<i1>
    }
  }
}
