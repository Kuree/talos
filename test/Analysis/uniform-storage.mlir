// RUN: talos-opt %s --test-talos-storage-writes='uniform' -o /dev/null 2>&1 | FileCheck %s

// From the default zero (6.8), complementing every bit preserves equality.
// A partial update or a word with both zeros and ones loses that invariant.
// CHECK: storage 0 uniform=1 direct=1
// CHECK-NEXT: storage 1 uniform=0 direct=1
// CHECK-NEXT: storage 2 uniform=0 direct=1
module {
  simulation.design @writes {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %x = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %y = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %z = simulation.context.storage %ctx[2] : !simulation.ref<i8>
      %old = simulation.ref.load %x : !simulation.ref<i8> -> i8
      %ones = arith.constant -1 : i8
      %new = arith.xori %old, %ones : i8
      simulation.ref.store %new to %x : i8, !simulation.ref<i8>
      %bit = simulation.ref.extract %y from 2 : !simulation.ref<i8> -> !simulation.ref<i1>
      %one = arith.constant true
      simulation.ref.store %one to %bit : i1, !simulation.ref<i1>
      %mask = arith.constant 5 : i8
      simulation.ref.store %mask to %z : i8, !simulation.ref<i8>
      simulation.return
    }
  }
}
