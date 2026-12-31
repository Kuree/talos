// RUN: talos-opt %s --test-talos-activation-memory='values=true visits=true' -o /dev/null 2>&1 | FileCheck %s

// A loop that joins all 4096 elements of an array into one value, and one that
// copies them. The value of each iteration depends on one more element. The
// analysis joins the inputs of each value once for each iteration, sources
// first: 7 or 9 values in the loop and 11 around it. The cost grows with the
// number of iterations and not with its square.
!array = !simulation.unpacked_array<0 : 4095 x i1>
module {
  simulation.design @long_loop {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !array design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : !array design
    simulation.code_unit.decl 1 in 0 function hierarchy "any"
    simulation.code_unit.decl 2 in 0 function hierarchy "prefix"

    // CHECK-LABEL: activation @any valid=1 complete=1
    // CHECK: values valid=1
    // CHECK-NEXT: value visits = 28683
    // CHECK-NEXT: value-input s0[0,4096){{$}}
    // CHECK-NEXT: output s1[0,1) s0[0,4096){{$}}
    simulation.func @any(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<!array>
      %out = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %none = arith.constant false
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %size = arith.constant 4096 : i32
      cf.br ^loop(%zero, %none : i32, i1)
    ^loop(%i: i32, %any: i1):
      %more = arith.cmpi slt, %i, %size : i32
      cf.cond_br %more, ^body, ^exit
    ^body:
      %element = simulation.ref.array_element %in[%i] : (!simulation.ref<!array>, i32) -> !simulation.ref<i1>
      %bit = simulation.ref.load %element : !simulation.ref<i1> -> i1
      %joined = arith.ori %any, %bit : i1
      %next = arith.addi %i, %one : i32
      cf.br ^loop(%next, %joined : i32, i1)
    ^exit:
      simulation.ref.store %any to %out : i1, !simulation.ref<i1>
      simulation.return
    }

    // CHECK-LABEL: activation @prefix valid=1 complete=1
    // CHECK: values valid=1
    // CHECK-NEXT: value visits = 36875
    // CHECK-NEXT: value-input s0[0,4096){{$}}
    // CHECK-NEXT: output s2[0,1) s0[0,1){{$}}
    // CHECK-NEXT: output s2[1,2) s0[0,2){{$}}
    // CHECK: output s2[4095,4096) s0[0,4096){{$}}
    simulation.func @prefix(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<!array>
      %out = simulation.context.storage %ctx[2] : !simulation.ref<!array>
      %none = arith.constant false
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %size = arith.constant 4096 : i32
      cf.br ^loop(%zero, %none : i32, i1)
    ^loop(%i: i32, %any: i1):
      %more = arith.cmpi slt, %i, %size : i32
      cf.cond_br %more, ^body, ^exit
    ^body:
      %element = simulation.ref.array_element %in[%i] : (!simulation.ref<!array>, i32) -> !simulation.ref<i1>
      %bit = simulation.ref.load %element : !simulation.ref<i1> -> i1
      %joined = arith.ori %any, %bit : i1
      %target = simulation.ref.array_element %out[%i] : (!simulation.ref<!array>, i32) -> !simulation.ref<i1>
      simulation.ref.store %joined to %target : i1, !simulation.ref<i1>
      %next = arith.addi %i, %one : i32
      cf.br ^loop(%next, %joined : i32, i1)
    ^exit:
      simulation.return
    }
  }
}
