// RUN: talos-opt %s --test-talos-postponed-changes -o /dev/null 2>&1 | FileCheck %s

// CHECK: design @postponed roots=[strobe_body]
// CHECK-NEXT: @strobe_body needs_checks=true
// CHECK-NEXT: simulation.ref.store ref
// CHECK-NEXT: simulation.nba.enqueue scheduled
// CHECK-NEXT: simulation.spawn action="starts a process"
// CHECK-NEXT: @ordinary_fn needs_checks=false

!c = !simulation.context
!r8 = !simulation.ref<i8>
module {
  simulation.design @postponed {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "strobe_body"
    simulation.code_unit.decl 2 in 0 initial hierarchy "ordinary_fn"

    simulation.func @strobe_body(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64, home_region = 16 : i32}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %v = arith.constant 1 : i8
      simulation.ref.store %v to %s : i8, !r8
      simulation.nba.enqueue %v to %s : (i8, !r8) -> ()
      %p = simulation.spawn @ordinary_fn(%ctx) : !c -> !simulation.process
      simulation.return
    }

    simulation.func @ordinary_fn(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      simulation.return
    }
  }
}
