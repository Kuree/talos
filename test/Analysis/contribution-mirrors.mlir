// RUN: talos-opt %s --test-talos-contribution-mirrors -o /dev/null 2>&1 | FileCheck %s

// CHECK: design @mirrors mirrors=[0]
// CHECK-NEXT: drive tag=sole id=0 low=0 exact=true
// CHECK-NEXT: drive tag=shared_a id=1 low=0 exact=true
// CHECK-NEXT: drive tag=shared_b id=2 low=0 exact=true

!c = !simulation.context
!d8 = !simulation.driver<i8>
module {
  simulation.design @mirrors {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : i8 design
    simulation.net.decl 1 in 0 : i8 design
    simulation.driver.decl 0 in 0 drives 0 : i8 design
    simulation.driver.decl 1 in 0 drives 1 : i8 design
    simulation.driver.decl 2 in 0 drives 1 : i8 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "drive_all"

    simulation.func @drive_all(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %val = arith.constant 5 : i8
      %d0 = simulation.context.driver %ctx[0] : !d8
      %d1 = simulation.context.driver %ctx[1] : !d8
      %d2 = simulation.context.driver %ctx[2] : !d8
      simulation.driver.drive %d0 = %val {test.tag = "sole"} : !d8, i8
      simulation.driver.drive %d1 = %val {test.tag = "shared_a"} : !d8, i8
      simulation.driver.drive %d2 = %val {test.tag = "shared_b"} : !d8, i8
      simulation.return
    }
  }
}
