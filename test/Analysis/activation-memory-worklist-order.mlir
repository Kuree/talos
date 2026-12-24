// RUN: talos-opt %s --test-talos-activation-memory='visits=true' -o /dev/null 2>&1 | FileCheck %s

// Two chains of tests, as a case statement in two iterations of a loop gives
// them. The block after a chain runs once, after all of its branches, and not
// once for each branch, which would repeat all blocks after it.
// CHECK: activation @chains valid=1 complete=0
// CHECK-NEXT: block visits = 13
// CHECK-NEXT: live-in s0[0,8) s1[0,6)
// CHECK-NEXT: must-write{{$}}
// CHECK-NEXT: may-write s1[0,6)
module {
  simulation.design @worklist_order {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "chains"
    simulation.func @chains(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %out = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %value = simulation.ref.load %in : !simulation.ref<i8> -> i8
      %one = arith.constant 1 : i8
      %two = arith.constant 2 : i8
      %three = arith.constant 3 : i8
      %is0_0 = arith.cmpi eq, %value, %one : i8
      cf.cond_br %is0_0, ^store0_0, ^test0_1
    ^store0_0:
      %bits0_0 = simulation.ref.extract %out from 0 : !simulation.ref<i8> -> !simulation.ref<i2>
      %old0_0 = simulation.ref.load %bits0_0 : !simulation.ref<i2> -> i2
      simulation.ref.store %old0_0 to %bits0_0 : i2, !simulation.ref<i2>
      cf.br ^test1_0
    ^test0_1:
      %is0_1 = arith.cmpi eq, %value, %two : i8
      cf.cond_br %is0_1, ^store0_1, ^test0_2
    ^store0_1:
      %bits0_1 = simulation.ref.extract %out from 2 : !simulation.ref<i8> -> !simulation.ref<i2>
      %old0_1 = simulation.ref.load %bits0_1 : !simulation.ref<i2> -> i2
      simulation.ref.store %old0_1 to %bits0_1 : i2, !simulation.ref<i2>
      cf.br ^test1_0
    ^test0_2:
      %is0_2 = arith.cmpi eq, %value, %three : i8
      cf.cond_br %is0_2, ^store0_2, ^test1_0
    ^store0_2:
      %bits0_2 = simulation.ref.extract %out from 4 : !simulation.ref<i8> -> !simulation.ref<i2>
      %old0_2 = simulation.ref.load %bits0_2 : !simulation.ref<i2> -> i2
      simulation.ref.store %old0_2 to %bits0_2 : i2, !simulation.ref<i2>
      cf.br ^test1_0
    ^test1_0:
      %is1_0 = arith.cmpi eq, %value, %one : i8
      cf.cond_br %is1_0, ^store1_0, ^test1_1
    ^store1_0:
      %bits1_0 = simulation.ref.extract %out from 0 : !simulation.ref<i8> -> !simulation.ref<i2>
      %old1_0 = simulation.ref.load %bits1_0 : !simulation.ref<i2> -> i2
      simulation.ref.store %old1_0 to %bits1_0 : i2, !simulation.ref<i2>
      cf.br ^done
    ^test1_1:
      %is1_1 = arith.cmpi eq, %value, %two : i8
      cf.cond_br %is1_1, ^store1_1, ^test1_2
    ^store1_1:
      %bits1_1 = simulation.ref.extract %out from 2 : !simulation.ref<i8> -> !simulation.ref<i2>
      %old1_1 = simulation.ref.load %bits1_1 : !simulation.ref<i2> -> i2
      simulation.ref.store %old1_1 to %bits1_1 : i2, !simulation.ref<i2>
      cf.br ^done
    ^test1_2:
      %is1_2 = arith.cmpi eq, %value, %three : i8
      cf.cond_br %is1_2, ^store1_2, ^done
    ^store1_2:
      %bits1_2 = simulation.ref.extract %out from 4 : !simulation.ref<i8> -> !simulation.ref<i2>
      %old1_2 = simulation.ref.load %bits1_2 : !simulation.ref<i2> -> i2
      simulation.ref.store %old1_2 to %bits1_2 : i2, !simulation.ref<i2>
      cf.br ^done
    ^done:
      simulation.return
    }
  }
}
