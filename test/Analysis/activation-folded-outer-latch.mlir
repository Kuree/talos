// RUN: talos-opt %s --test-talos-activation-regions -o %t.analyzed 2>&1 | FileCheck %s
// RUN: talos-opt %s -o %t.original
// RUN: diff %t.original %t.analyzed
// `for (i = 0; i < 4; ++i) for (j = i + 1; j < 4; ++j) d[i] |= s[j];` after
// CSE merged `++i` with the inner initializer `i + 1`: canonicalization then
// folded the empty outer latch, so the outer backedge is the inner header's
// exit edge. The prepared activation restores a plain latch on its private
// copy, which proves both loops finite (IEEE 1800-2023 12.7.1) and lets the
// memory analysis follow each outer iteration's inner initializer exactly:
// s[0] is never read, and d[3] is cleared but never merged (its inner loop
// runs zero times). The source function is unchanged.
!array = !simulation.unpacked_array<0 : 3 x i8>
module {
  simulation.design @latches {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !array design
    simulation.storage.decl 1 in 0 : !array design
    simulation.storage.decl 2 in 0 : i8 design
    // CHECK-LABEL: regions @triangular valid=1
    // CHECK-NEXT: node cf.br read:s0[8,32) read:s1[0,24) write:s1[0,32)
    // CHECK-NOT: node
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "triangular"
    simulation.func @triangular(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 1 : i64} {
      %src = simulation.context.storage %ctx[0] : !simulation.ref<!array>
      %dst = simulation.context.storage %ctx[1] : !simulation.ref<!array>
      %zero = arith.constant 0 : i8
      %one = arith.constant 1 : i8
      %limit = arith.constant 4 : i8
      cf.br ^outer(%zero : i8)
    ^outer(%i: i8):
      %more = arith.cmpi slt, %i, %limit : i8
      cf.cond_br %more, ^enter, ^wait
    ^enter:
      %next = arith.addi %i, %one : i8
      %d = simulation.ref.array_element %dst[%i] : (!simulation.ref<!array>, i8) -> !simulation.ref<i8>
      simulation.ref.store %zero to %d : i8, !simulation.ref<i8>
      cf.br ^inner(%next : i8)
    ^inner(%j: i8):
      %again = arith.cmpi slt, %j, %limit : i8
      cf.cond_br %again, ^body, ^outer(%next : i8)
    ^body:
      %s = simulation.ref.array_element %src[%j] : (!simulation.ref<!array>, i8) -> !simulation.ref<i8>
      %v = simulation.ref.load %s : !simulation.ref<i8> -> i8
      %old = simulation.ref.load %d : !simulation.ref<i8> -> i8
      %merged = arith.ori %old, %v : i8
      simulation.ref.store %merged to %d : i8, !simulation.ref<i8>
      %jnext = arith.addi %j, %one : i8
      cf.br ^inner(%jnext : i8)
    ^wait:
      simulation.suspend.change %src to ^resume : !simulation.ref<!array>
    ^resume:
      cf.br ^outer(%zero : i8)
    }
    // A loaded outer bound is no invariant, so the restored latch proves
    // nothing and the activation still has an unproven cycle.
    // CHECK-LABEL: regions @loaded_bound valid=0 reason=termination
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "loaded_bound"
    simulation.func @loaded_bound(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 2 : i64} {
      %src = simulation.context.storage %ctx[0] : !simulation.ref<!array>
      %dst = simulation.context.storage %ctx[1] : !simulation.ref<!array>
      %count = simulation.context.storage %ctx[2] : !simulation.ref<i8>
      %zero = arith.constant 0 : i8
      %one = arith.constant 1 : i8
      %limit = arith.constant 4 : i8
      cf.br ^outer(%zero : i8)
    ^outer(%i: i8):
      %bound = simulation.ref.load %count : !simulation.ref<i8> -> i8
      %more = arith.cmpi slt, %i, %bound : i8
      cf.cond_br %more, ^enter, ^wait
    ^enter:
      %next = arith.addi %i, %one : i8
      %d = simulation.ref.array_element %dst[%i] : (!simulation.ref<!array>, i8) -> !simulation.ref<i8>
      simulation.ref.store %zero to %d : i8, !simulation.ref<i8>
      cf.br ^inner(%next : i8)
    ^inner(%j: i8):
      %again = arith.cmpi slt, %j, %limit : i8
      cf.cond_br %again, ^body, ^outer(%next : i8)
    ^body:
      %s = simulation.ref.array_element %src[%j] : (!simulation.ref<!array>, i8) -> !simulation.ref<i8>
      %v = simulation.ref.load %s : !simulation.ref<i8> -> i8
      simulation.ref.store %v to %d : i8, !simulation.ref<i8>
      %jnext = arith.addi %j, %one : i8
      cf.br ^inner(%jnext : i8)
    ^wait:
      simulation.suspend.change %src to ^resume : !simulation.ref<!array>
    ^resume:
      cf.br ^outer(%zero : i8)
    }
  }
}
