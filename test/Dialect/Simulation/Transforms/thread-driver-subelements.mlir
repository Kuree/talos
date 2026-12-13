// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

!vector = !simulation.packed_array<1 : 0 x i1>
!driver = !simulation.driver<!vector>
!bitdriver = !simulation.driver<i1>

module {
  simulation.design @selections {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.bits"
    simulation.net.decl 0 in 0 : !vector design
    simulation.driver.decl 0 in 0 drives 0 : !vector design

    // The two constant selections name the same bits on every activation.
    // CHECK-LABEL: simulation.func @bits
    // CHECK: cf.br ^[[LOOP:bb[0-9]+]]{{$}}
    // CHECK: ^[[LOOP]]:
    // CHECK-DAG: simulation.driver.subelement %arg1{{\[\[0\]\]}}
    // CHECK-DAG: simulation.driver.subelement %arg1{{\[\[1\]\]}}
    // CHECK: simulation.suspend.delay {{.*}} to ^[[LOOP]]{{ *$}}
    simulation.func @bits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %driver: !driver {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      %lo = simulation.driver.subelement %driver[[0]] : !driver -> !bitdriver
      %hi = simulation.driver.subelement %driver[[1]] : !driver -> !bitdriver
      %one = arith.constant true
      simulation.driver.drive %lo = %one : !bitdriver, i1
      simulation.driver.drive %hi = %one : !bitdriver, i1
      cf.br ^loop
    ^loop:
      %a = simulation.driver.read %lo : !bitdriver -> i1
      %b = simulation.driver.read %hi : !bitdriver -> i1
      simulation.driver.drive %lo = %b : !bitdriver, i1
      simulation.driver.drive %hi = %a : !bitdriver, i1
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^loop
    }
  }
}
