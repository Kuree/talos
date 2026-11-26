// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-mark-bounded-loops)))' | FileCheck %s

// `for (i = 0; i < 81; ++i) for (j = i + 1; j < 81; ++j) ...` after CSE
// merged `++i` with the inner initializer `i + 1`: canonicalization then
// folded the empty outer latch, so the outer backedge is the inner header's
// exit edge. Marking restores the latch block where that proves the loop
// bounded, and marks both loops. An outer bound reloaded from the design on
// every iteration proves nothing: that nest keeps its CFG, with the inner exit
// edge still the outer backedge. Its inner loop, finite from any start, keeps
// its own marks as before; the outer loop gets none.
// A latch also goes missing when a `case` arm, a `break` test or the header
// itself branches straight back: the restored latch carries the arm's
// operands, and the other arms stay early exits. A restored latch is kept only
// if its loop is proven on the final CFG: @nested_envelope's middle loop is
// proven only through the induction range of its outer loop, which is not
// itself finite, so neither keeps a latch.
module {
  simulation.design @loops {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "triangular"
    simulation.code_unit.decl 2 in 0 initial hierarchy "reloaded_bound"
    simulation.code_unit.decl 3 in 0 initial hierarchy "switch_case"
    simulation.code_unit.decl 4 in 0 initial hierarchy "self_loop"
    simulation.code_unit.decl 5 in 0 initial hierarchy "early_exit"
    simulation.code_unit.decl 6 in 0 initial hierarchy "nested_envelope"

    // CHECK-LABEL: simulation.func @triangular
    // CHECK: ^bb1(%[[I:.*]]: i32):
    // CHECK: cf.cond_br %{{.*}}, ^bb2, ^bb{{[0-9]+}} {schedule.bounded_loop_header}
    // CHECK: ^bb2:
    // CHECK-NEXT: %[[NEXT:.*]] = arith.addi %[[I]]
    // CHECK: ^bb3(%{{.*}}: i32):
    // CHECK: cf.cond_br %{{.*}}, ^bb5, ^[[LATCH:bb[0-9]+]] {schedule.bounded_loop_header}
    // CHECK: ^[[LATCH]]:
    // CHECK-NEXT: cf.br ^bb1(%[[NEXT]] : i32) {schedule.bounded_loop_latch}
    // CHECK: cf.br ^bb3(%{{.*}} : i32) {schedule.bounded_loop_latch}
    simulation.func @triangular(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 1 : i32, code_unit_id = 1 : i64} {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %limit = arith.constant 81 : i32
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
      simulation.ref.store %j to %out : i32, !simulation.ref<i32>
      %jnext = arith.addi %j, %one : i32
      cf.br ^inner(%jnext : i32)
    ^exit:
      simulation.return
    }

    // CHECK-LABEL: simulation.func @reloaded_bound
    // CHECK: cf.cond_br %{{.*}}, ^bb2, ^bb5{{$}}
    // CHECK: cf.cond_br %{{.*}}, ^bb4, ^bb1(%{{.*}} : i32) {schedule.bounded_loop_header}
    // CHECK-NEXT: ^bb4:
    // CHECK: cf.br ^bb3(%{{.*}} : i32) {schedule.bounded_loop_latch}
    // CHECK-NOT: bounded_loop
    // CHECK: simulation.return
    simulation.func @reloaded_bound(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %count: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 1 : i32, code_unit_id = 2 : i64} {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %limit = arith.constant 81 : i32
      cf.br ^outer(%zero : i32)
    ^outer(%i: i32):
      %bound = simulation.ref.load %count : !simulation.ref<i32> -> i32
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

    // CHECK-LABEL: simulation.func @switch_case
    // CHECK: cf.cond_br %{{.*}}, ^bb2, ^bb4 {schedule.bounded_loop_header}
    // CHECK: cf.switch %{{.*}} : i32, [
    // CHECK-NEXT: default: ^bb4,
    // CHECK-NEXT: 5: ^bb3,
    // CHECK-NEXT: 7: ^bb4
    // CHECK: ^bb3:
    // CHECK-NEXT: cf.br ^bb1(%{{.*}}, %{{.*}} : i32, i32) {schedule.bounded_loop_latch}
    simulation.func @switch_case(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selref: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 1 : i32, code_unit_id = 3 : i64} {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %two = arith.constant 2 : i32
      %limit = arith.constant 8 : i32
      cf.br ^outer(%zero, %one : i32, i32)
    ^outer(%i: i32, %acc: i32):
      %more = arith.cmpi slt, %i, %limit : i32
      cf.cond_br %more, ^body, ^exit
    ^body:
      simulation.ref.store %acc to %out : i32, !simulation.ref<i32>
      %sel = simulation.ref.load %selref : !simulation.ref<i32> -> i32
      %next = arith.addi %i, %one : i32
      %acc2 = arith.addi %acc, %two : i32
      cf.switch %sel : i32, [
        default: ^exit,
        5: ^outer(%next, %acc2 : i32, i32),
        7: ^exit
      ]
    ^exit:
      simulation.return
    }

    // CHECK-LABEL: simulation.func @self_loop
    // CHECK: cf.cond_br %{{.*}}, ^bb2, ^bb3 {schedule.bounded_loop_header}
    // CHECK-NEXT: ^bb2:
    // CHECK-NEXT: cf.br ^bb1(%{{.*}} : i32) {schedule.bounded_loop_latch}
    simulation.func @self_loop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 1 : i32, code_unit_id = 4 : i64} {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %limit = arith.constant 8 : i32
      cf.br ^head(%zero : i32)
    ^head(%i: i32):
      simulation.ref.store %i to %out : i32, !simulation.ref<i32>
      %next = arith.addi %i, %one : i32
      %more = arith.cmpi slt, %i, %limit : i32
      cf.cond_br %more, ^head(%next : i32), ^exit
    ^exit:
      simulation.return
    }

    // CHECK-LABEL: simulation.func @early_exit
    // CHECK: cf.cond_br %{{.*}}, ^bb2, ^bb4 {schedule.bounded_loop_header}
    // CHECK: cf.cond_br %{{.*}}, ^bb4, ^bb3{{$}}
    // CHECK-NEXT: ^bb3:
    // CHECK-NEXT: cf.br ^bb1(%{{.*}} : i32) {schedule.bounded_loop_latch}
    simulation.func @early_exit(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %stopref: !simulation.ref<i1> {simulation.capture_kind = 1 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 1 : i32, code_unit_id = 5 : i64} {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %limit = arith.constant 8 : i32
      cf.br ^head(%zero : i32)
    ^head(%i: i32):
      %more = arith.cmpi slt, %i, %limit : i32
      cf.cond_br %more, ^body, ^exit
    ^body:
      simulation.ref.store %i to %out : i32, !simulation.ref<i32>
      %stop = simulation.ref.load %stopref : !simulation.ref<i1> -> i1
      %next = arith.addi %i, %one : i32
      cf.cond_br %stop, ^exit, ^head(%next : i32)
    ^exit:
      simulation.return
    }

    // for (i = 0; i < 4; ++i) begin
    //   for (j = 0; j < i; j += 2) for (k = 0; k < 3; ++k) out = k;
    //   while (c) out = 0; end
    // Only the innermost loop is proven and marked.
    // CHECK-LABEL: simulation.func @nested_envelope
    // CHECK: cf.cond_br %{{.*}}, ^bb2, ^bb9{{$}}
    // CHECK: cf.cond_br %{{.*}}, ^bb4, ^bb7{{$}}
    // CHECK: cf.cond_br %{{.*}}, ^bb6, ^bb3(%{{.*}} : i8) {schedule.bounded_loop_header}
    // CHECK: ^bb6:
    // CHECK: cf.br ^bb5(%{{.*}} : i8) {schedule.bounded_loop_latch}
    // CHECK-NEXT: ^bb7:
    // CHECK: cf.cond_br %{{.*}}, ^bb8, ^bb1(%{{.*}} : i8){{$}}
    // CHECK-NOT: bounded_loop
    // CHECK: simulation.return
    simulation.func @nested_envelope(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %cref: !simulation.ref<i1> {simulation.capture_kind = 1 : i32}, %out: !simulation.ref<i8> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 1 : i32, code_unit_id = 6 : i64} {
      %c0 = arith.constant 0 : i8
      %c1 = arith.constant 1 : i8
      %c2 = arith.constant 2 : i8
      %c3 = arith.constant 3 : i8
      %c4 = arith.constant 4 : i8
      cf.br ^outer(%c0 : i8)
    ^outer(%i: i8):
      %more = arith.cmpi slt, %i, %c4 : i8
      cf.cond_br %more, ^enter, ^exit
    ^enter:
      cf.br ^middle(%c0 : i8)
    ^middle(%j: i8):
      %below = arith.cmpi slt, %j, %i : i8
      cf.cond_br %below, ^step, ^wait
    ^step:
      %jnext = arith.addi %j, %c2 : i8
      cf.br ^inner(%c0 : i8)
    ^inner(%k: i8):
      %again = arith.cmpi slt, %k, %c3 : i8
      cf.cond_br %again, ^body, ^middle(%jnext : i8)
    ^body:
      simulation.ref.store %k to %out : i8, !simulation.ref<i8>
      %knext = arith.addi %k, %c1 : i8
      cf.br ^inner(%knext : i8)
    ^wait:
      %c = simulation.ref.load %cref : !simulation.ref<i1> -> i1
      %inext = arith.addi %i, %c1 : i8
      cf.cond_br %c, ^hold, ^outer(%inext : i8)
    ^hold:
      simulation.ref.store %c0 to %out : i8, !simulation.ref<i8>
      cf.br ^wait
    ^exit:
      simulation.return
    }
  }
}
