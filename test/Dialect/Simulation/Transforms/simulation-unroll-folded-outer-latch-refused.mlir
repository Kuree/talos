// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-unroll-bounded-loops{maximum-loop-size=1})))' -o %t.after
// RUN: talos-opt %s -o %t.before
// RUN: diff %t.before %t.after
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-unroll-bounded-loops{maximum-loop-size=100000000})))' | FileCheck %s

// The restored outer latch exists only on disposable copies. A nest it does
// not let replication commit keeps its original CFG, including the folded
// latch: an outer bound loaded from the design (also where an always_comb
// process loop shares the outer header, so the nest needs an initializer
// funnel), a replicated body over the cost budget (the first three RUNs), or a
// construction over the hard ceiling.
// Without a cost budget, the ceiling alone decides: the triangular nest below
// fits it at bound 60 and exceeds it at bound 61, both within the 64-trip
// limit of a single loop.
module {
  simulation.design @loops {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "loaded_bound"
    simulation.code_unit.decl 2 in 0 function hierarchy "at_ceiling"
    simulation.code_unit.decl 3 in 0 function hierarchy "over_ceiling"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "process_reloaded_bound"
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    // CHECK-LABEL: simulation.func @loaded_bound
    // CHECK: cf.cond_br %{{.*}}, ^bb{{[0-9]+}}, ^bb1(%{{.*}} : i32)
    simulation.func @loaded_bound(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %count: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 8 : i32, code_unit_id = 1 : i64} {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %limit = arith.constant 3 : i32
      %bound = simulation.ref.load %count : !simulation.ref<i32> -> i32
      cf.br ^outer(%zero : i32)
    ^outer(%i: i32):
      %more = arith.cmpi slt, %i, %bound : i32
      cf.cond_br %more, ^enter, ^exit
    ^enter:
      %next = arith.addi %i, %one : i32
      cf.br ^inner(%next : i32)
    ^inner(%j: i32):
      %again = arith.cmpi slt, %j, %limit : i32
      cf.cond_br %again, ^body, ^outer(%next : i32)
    ^body:
      simulation.ref.store %j to %out : i32, !simulation.ref<i32>
      %jnext = arith.addi %j, %one : i32
      cf.br ^inner(%jnext : i32)
    ^exit:
      simulation.return
    }
    // CHECK-LABEL: simulation.func @at_ceiling
    // CHECK-NOT: cf.
    // CHECK: simulation.return
    simulation.func @at_ceiling(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 8 : i32, code_unit_id = 2 : i64} {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %four = arith.constant 4 : i32
      %limit = arith.constant 60 : i32
      cf.br ^outer(%zero : i32)
    ^outer(%i: i32):
      %more = arith.cmpi slt, %i, %limit : i32
      cf.cond_br %more, ^enter, ^exit
    ^enter:
      %next = arith.addi %i, %one : i32
      cf.br ^inner(%next : i32)
    ^inner(%j: i32):
      %again = arith.cmpi slt, %j, %limit : i32
      cf.cond_br %again, ^body, ^outer(%next : i32)
    ^body:
      %row = arith.muli %i, %four : i32
      %value = arith.addi %row, %j : i32
      simulation.ref.store %value to %out : i32, !simulation.ref<i32>
      %jnext = arith.addi %j, %one : i32
      cf.br ^inner(%jnext : i32)
    ^exit:
      simulation.return
    }
    // CHECK-LABEL: simulation.func @over_ceiling
    // CHECK: cf.cond_br %{{.*}}, ^bb{{[0-9]+}}, ^bb1(%{{.*}} : i32)
    simulation.func @over_ceiling(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 8 : i32, code_unit_id = 3 : i64} {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %four = arith.constant 4 : i32
      %limit = arith.constant 61 : i32
      cf.br ^outer(%zero : i32)
    ^outer(%i: i32):
      %more = arith.cmpi slt, %i, %limit : i32
      cf.cond_br %more, ^enter, ^exit
    ^enter:
      %next = arith.addi %i, %one : i32
      cf.br ^inner(%next : i32)
    ^inner(%j: i32):
      %again = arith.cmpi slt, %j, %limit : i32
      cf.cond_br %again, ^body, ^outer(%next : i32)
    ^body:
      %row = arith.muli %i, %four : i32
      %value = arith.addi %row, %j : i32
      simulation.ref.store %value to %out : i32, !simulation.ref<i32>
      %jnext = arith.addi %j, %one : i32
      cf.br ^inner(%jnext : i32)
    ^exit:
      simulation.return
    }
    // CHECK-LABEL: simulation.func @process_reloaded_bound
    // CHECK: cf.cond_br %{{.*}}, ^bb{{[0-9]+}}, ^bb1(%{{.*}} : i8)
    simulation.func @process_reloaded_bound(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 4 : i64} {
      %count = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %out = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %zero = arith.constant 0 : i8
      %one = arith.constant 1 : i8
      %limit = arith.constant 3 : i8
      cf.br ^outer(%zero : i8)
    ^outer(%i: i8):
      %bound = simulation.ref.load %count : !simulation.ref<i8> -> i8
      %more = arith.cmpi slt, %i, %bound : i8
      cf.cond_br %more, ^enter, ^wait
    ^enter:
      %next = arith.addi %i, %one : i8
      cf.br ^inner(%next : i8)
    ^inner(%j: i8):
      %again = arith.cmpi slt, %j, %limit : i8
      cf.cond_br %again, ^body, ^outer(%next : i8)
    ^body:
      simulation.ref.store %j to %out : i8, !simulation.ref<i8>
      %jnext = arith.addi %j, %one : i8
      cf.br ^inner(%jnext : i8)
    ^wait:
      simulation.suspend.change %count to ^resume : !simulation.ref<i8>
    ^resume:
      cf.br ^outer(%zero : i8)
    }
  }
}
