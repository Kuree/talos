// RUN: talos-opt %s --test-talos-storage-writes='uniform' -o /dev/null 2>&1 | FileCheck %s

// Include zero at startup and both possible whole writes (6.8). Neither
// the partial overwrite nor a copy of its target has a known mask.
// CHECK: storage 0 possible ones=5
// CHECK-NEXT: storage 1 possible ones=11
// CHECK-NEXT: storage 2 possible ones=15
// CHECK-NOT: possible ones
!ref = !simulation.ref<i8>
module {
  simulation.design @copies {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %lo = simulation.context.storage %ctx[0] : !ref
      %hi = simulation.context.storage %ctx[1] : !ref
      %x = simulation.context.storage %ctx[2] : !ref
      %y = simulation.context.storage %ctx[3] : !ref
      %z = simulation.context.storage %ctx[4] : !ref
      %a = arith.constant 5 : i8
      %b = arith.constant 11 : i8
      simulation.ref.store %a to %lo : i8, !ref
      simulation.ref.store %b to %hi : i8, !ref
      %l = simulation.ref.load %lo : !ref -> i8
      %h = simulation.ref.load %hi : !ref -> i8
      simulation.ref.store %l to %x : i8, !ref
      simulation.ref.store %h to %x : i8, !ref
      %bit = simulation.ref.extract %y from 5 : !ref -> !simulation.ref<i1>
      %one = arith.constant true
      simulation.ref.store %one to %bit : i1, !simulation.ref<i1>
      %v = simulation.ref.load %y : !ref -> i8
      simulation.ref.store %v to %z : i8, !ref
      simulation.return
    }
  }
}
