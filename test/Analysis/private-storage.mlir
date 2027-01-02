// RUN: talos-opt %s --test-talos-private-storage -o /dev/null 2>&1 | FileCheck %s

// CHECK: design @priv_storage private_roots=1
// CHECK-NEXT: storage 0 owner=@owner_fn loads=1 stores=1 promotable=true

!c = !simulation.context
!r8 = !simulation.ref<i8>
module {
  simulation.design @priv_storage {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "owner_fn"
    simulation.code_unit.decl 2 in 0 function hierarchy "other_fn"

    simulation.func @owner_fn(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i8 <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s0 = simulation.context.storage %ctx[0] : !r8
      %s1 = simulation.context.storage %ctx[1] : !r8
      %v = simulation.ref.load %s0 : !r8 -> i8
      simulation.ref.store %v to %s0 : i8, !r8
      %shared = simulation.ref.load %s1 : !r8 -> i8
      simulation.return %shared : i8
    }

    simulation.func @other_fn(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %s1 = simulation.context.storage %ctx[1] : !r8
      %k = arith.constant 2 : i8
      simulation.ref.store %k to %s1 : i8, !r8
      simulation.return
    }
  }
}
