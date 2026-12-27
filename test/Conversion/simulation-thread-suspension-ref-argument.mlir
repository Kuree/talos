// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// An argument passed by reference (IEEE 1800-2023 13.5.2) that is used again
// after a wait is made again there from the variable, which crosses the wait
// as a plain reference. The saved argument handle would be managed state, and
// a process that saves managed state does not keep its native code.

// CHECK-LABEL: simulation.func private @again(
// CHECK: simulation.suspend.edge posedge %{{[^ ]+}} to ^[[TICK:bb[0-9]+]] :
// CHECK-NOT: !simulation.argument_ref
// CHECK: ^[[TICK]]:
// CHECK: %[[AGAIN:.+]] = simulation.argument_ref.from_ref
// CHECK-NEXT: simulation.argument_ref.load %[[AGAIN]]

// The variable of the process itself lives in a box that the handle owns: the
// handle crosses the wait.
// CHECK-LABEL: simulation.func private @own(
// CHECK: %[[OWN:.+]] = simulation.argument_ref.from_ref
// CHECK: simulation.suspend.edge posedge {{.*}}%[[OWN]]
module {
  simulation.design @ref_argument_suspension {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.again"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.own"
    simulation.func private @again(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i8> {simulation.capture_kind = 1 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %argument = simulation.argument_ref.from_ref %v : !simulation.ref<i8> -> !simulation.argument_ref<i8>
      %first = simulation.argument_ref.load %argument : !simulation.argument_ref<i8> -> i8
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^tick : !simulation.ref<i1>
    ^tick:
      %next = simulation.argument_ref.load %argument : !simulation.argument_ref<i8> -> i8
      cf.br ^wait
    }

    simulation.func private @own(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %zero = arith.constant 0 : i8
      %cell = simulation.ref.alloc %zero : i8 -> !simulation.ref<i8>
      %argument = simulation.argument_ref.from_ref %cell : !simulation.ref<i8> -> !simulation.argument_ref<i8>
      simulation.suspend.edge posedge %clk to ^tick : !simulation.ref<i1>
    ^tick:
      %next = simulation.argument_ref.load %argument : !simulation.argument_ref<i8> -> i8
      simulation.return
    }
  }
}
