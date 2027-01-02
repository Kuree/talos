// RUN: talos-opt %s --test-talos-guarded-cover -o /dev/null 2>&1 | FileCheck %s

// CHECK: @covered state_empty=false path_empty=false
// CHECK-NEXT: simulation.ref.load tag=covered_load state=true path=false
// CHECK-NEXT: simulation.ref.load tag=path_load state=false path=true
// CHECK-NEXT: simulation.ref.store tag=uncovered_store state=false path=false

!c = !simulation.context
!r8 = !simulation.ref<!simulation.logic<8>>
module {
  simulation.design @guard_cover {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<8> design
    simulation.storage.decl 1 in 0 : !simulation.logic<8> design
    simulation.storage.decl 2 in 0 : !simulation.logic<8> design
    simulation.code_unit.decl 1 in 0 function hierarchy "covered"

    simulation.func @covered(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> attributes {
      schedule.eval.known_state = array<i64: 1, 0, 0, 8>,
      schedule.eval.known_path_state = array<i64: 1, 1, 0, 8>
    } {
      %s0 = simulation.context.storage %ctx[0] : !r8
      %s1 = simulation.context.storage %ctx[1] : !r8
      %s2 = simulation.context.storage %ctx[2] : !r8
      %v0 = simulation.ref.load %s0 {test.tag = "covered_load"} : !r8 -> !simulation.logic<8>
      %v1 = simulation.ref.load %s1 {test.tag = "path_load"} : !r8 -> !simulation.logic<8>
      simulation.ref.store %v0 to %s2 {test.tag = "uncovered_store"} : !simulation.logic<8>, !r8
      simulation.return
    }
  }
}
