// RUN: talos-opt %s --test-talos-observer-writes -o /dev/null 2>&1 | FileCheck %s

// CHECK: design @obs_writes any=true unknown=false
// CHECK-NEXT: storage 0 may_write=false
// CHECK-NEXT: storage 1 may_write=true

!c = !simulation.context
!r8 = !simulation.ref<i8>
module {
  simulation.design @obs_writes {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "waiter"
    simulation.code_unit.decl 2 in 0 observer hierarchy "obs_fn"

    simulation.func @waiter(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %s0 = simulation.context.storage %ctx[0] : !r8
      %obs = simulation.observer.bind @obs_fn values(%s0 : !r8) captures 0 : !simulation.observer<i8>
      simulation.return
    }

    simulation.func @obs_fn(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i8 <{entry_kind = 14 : i32, code_unit_id = 2 : i64}> {
      %s0 = simulation.context.storage %ctx[0] : !r8
      %s1 = simulation.context.storage %ctx[1] : !r8
      %v = simulation.ref.load %s0 : !r8 -> i8
      simulation.ref.store %v to %s1 : i8, !r8
      simulation.return %v : i8
    }
  }
}
