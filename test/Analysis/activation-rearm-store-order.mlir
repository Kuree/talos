// RUN: talos-opt %s '--test-talos-activation-regions=functions=first,second canonical-controls=true rearm-interleaving=true dump=true' -o /dev/null 2>&1 | FileCheck %s

// Two always_comb blocks wake each other. The search for a pulse looks at the
// writes of a block in the order of the program, so that its limits give the
// same answer in each run of the compiler.

// CHECK: rearm interleaving: components=1
// CHECK-NEXT: pulse @first: proved store guard {{.*}} arith.constant 1 : i8
// CHECK-NEXT: pulse @first: proved store guard {{.*}} arith.constant 2 : i8
// CHECK-NEXT: pulse @first: proved store guard {{.*}} arith.constant 3 : i8
// CHECK-NEXT: pulse @first: proved store guard {{.*}} arith.constant 4 : i8
// CHECK-NEXT: pulse @first: proved store guard {{.*}} arith.constant 5 : i8
// CHECK-NEXT: pulse @first: proved store guard {{.*}} arith.constant 6 : i8
// CHECK-NEXT: pulse @first: proved store guard {{.*}} arith.constant 7 : i8
// CHECK-NEXT: pulse @first: proved store guard {{.*}} arith.constant 8 : i8
// CHECK-NEXT: pulse @second: proved store guard {{.*}} arith.constant false
// CHECK-NEXT: pulse @second: proved store guard {{.*}} arith.constant true
module {
  simulation.design @store_order {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.second"
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %y = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %c1 = arith.constant 1 : i8
      %c2 = arith.constant 2 : i8
      %c3 = arith.constant 3 : i8
      %c4 = arith.constant 4 : i8
      %c5 = arith.constant 5 : i8
      %c6 = arith.constant 6 : i8
      %c7 = arith.constant 7 : i8
      %c8 = arith.constant 8 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %c1 to %y : i8, !simulation.ref<i8>
      simulation.ref.store %c2 to %y : i8, !simulation.ref<i8>
      simulation.ref.store %c3 to %y : i8, !simulation.ref<i8>
      simulation.ref.store %c4 to %y : i8, !simulation.ref<i8>
      simulation.ref.store %c5 to %y : i8, !simulation.ref<i8>
      simulation.ref.store %c6 to %y : i8, !simulation.ref<i8>
      simulation.ref.store %c7 to %y : i8, !simulation.ref<i8>
      simulation.ref.store %c8 to %y : i8, !simulation.ref<i8>
      simulation.suspend.change %x to ^body : !simulation.ref<i1>
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %y = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %zero = arith.constant false
      %one = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %x : i1, !simulation.ref<i1>
      simulation.ref.store %one to %x : i1, !simulation.ref<i1>
      simulation.suspend.change %y to ^body : !simulation.ref<i8>
    }
  }
}
