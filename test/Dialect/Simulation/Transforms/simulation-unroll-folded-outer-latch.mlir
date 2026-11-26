// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-unroll-bounded-loops{maximum-loop-size=1000})))' | FileCheck %s

// `for (i = 0; i < 3; ++i) for (j = i + 1; j < 3; ++j) out = i * 4 + j;`
// after CSE merged `++i` with the inner initializer `i + 1`: canonicalization
// then folded the empty outer latch, so the outer backedge is the inner
// header's exit edge and the nest has no plain outer latch. Replication
// restores the latch on its disposable copy and keeps every iteration's store
// in source order (IEEE 1800-2023 4.6, 12.7.1): (0,1), (0,2), (1,2).
// The same folded latch arises in a four-state loop whose body uses `i + 1`,
// and in an always_comb process whose loop is its first statement, where the
// process loop shares the outer header and needs an initializer funnel too.
module {
  simulation.design @loops {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "triangular"
    simulation.code_unit.decl 2 in 0 function hierarchy "four_state_step"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "process_header"
    simulation.storage.decl 0 in 0 : !simulation.unpacked_array<0 : 2 x i8> design
    simulation.storage.decl 1 in 0 : !simulation.unpacked_array<0 : 2 x i8> design
    // CHECK-LABEL: simulation.func @triangular
    // CHECK-DAG: %[[C1:.*]] = arith.constant 1 : i32
    // CHECK-DAG: %[[C2:.*]] = arith.constant 2 : i32
    // CHECK-DAG: %[[C6:.*]] = arith.constant 6 : i32
    // CHECK-NOT: cf.
    // CHECK: simulation.ref.store %[[C1]] to %{{.*}}
    // CHECK-NEXT: simulation.ref.store %[[C2]] to %{{.*}}
    // CHECK-NEXT: simulation.ref.store %[[C6]] to %{{.*}}
    // CHECK-NEXT: simulation.return
    simulation.func @triangular(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 8 : i32, code_unit_id = 1 : i64} {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %four = arith.constant 4 : i32
      %limit = arith.constant 3 : i32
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

    // for (logic [7:0] i = 0; i < 3; i++) begin out = i + 1;
    //   for (logic [7:0] j = 0; j < 3; j++) out = j; end
    // CHECK-LABEL: simulation.func @four_state_step
    // CHECK-DAG: %[[V0:.*]] = simulation.logic.constant 0 : i8, 0 : i8
    // CHECK-DAG: %[[V1:.*]] = simulation.logic.constant 1 : i8, 0 : i8
    // CHECK-DAG: %[[V2:.*]] = simulation.logic.constant 2 : i8, 0 : i8
    // CHECK-DAG: %[[V3:.*]] = simulation.logic.constant 3 : i8, 0 : i8
    // CHECK-NOT: cf.
    // CHECK: simulation.ref.store %[[V1]] to
    // CHECK-NEXT: simulation.ref.store %[[V0]] to
    // CHECK-NEXT: simulation.ref.store %[[V1]] to
    // CHECK-NEXT: simulation.ref.store %[[V2]] to
    // CHECK-NEXT: simulation.ref.store %[[V2]] to
    // CHECK-NEXT: simulation.ref.store %[[V0]] to
    // CHECK-NEXT: simulation.ref.store %[[V1]] to
    // CHECK-NEXT: simulation.ref.store %[[V2]] to
    // CHECK-NEXT: simulation.ref.store %[[V3]] to
    // CHECK-NEXT: simulation.ref.store %[[V0]] to
    // CHECK-NEXT: simulation.ref.store %[[V1]] to
    // CHECK-NEXT: simulation.ref.store %[[V2]] to
    // CHECK-NEXT: simulation.return
    simulation.func @four_state_step(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 1 : i32}) attributes {entry_kind = 8 : i32, code_unit_id = 2 : i64} {
      %zero = simulation.logic.constant 0 : i8, 0 : i8 : !simulation.logic<8>
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !simulation.logic<8>
      %limit = simulation.logic.constant 3 : i8, 0 : i8 : !simulation.logic<8>
      cf.br ^outer(%zero : !simulation.logic<8>)
    ^outer(%i: !simulation.logic<8>):
      %more = simulation.logic.compare slt %i, %limit : (!simulation.logic<8>, !simulation.logic<8>) -> !simulation.logic<1>
      %test = simulation.logic.is_true %more : !simulation.logic<1>
      cf.cond_br %test, ^enter, ^exit
    ^enter:
      %next = simulation.logic.binary add %i, %one : !simulation.logic<8>
      simulation.ref.store %next to %out : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      cf.br ^inner(%zero : !simulation.logic<8>)
    ^inner(%j: !simulation.logic<8>):
      %again = simulation.logic.compare slt %j, %limit : (!simulation.logic<8>, !simulation.logic<8>) -> !simulation.logic<1>
      %stay = simulation.logic.is_true %again : !simulation.logic<1>
      cf.cond_br %stay, ^body, ^outer(%next : !simulation.logic<8>)
    ^body:
      simulation.ref.store %j to %out : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      %jnext = simulation.logic.binary add %j, %one : !simulation.logic<8>
      cf.br ^inner(%jnext : !simulation.logic<8>)
    ^exit:
      simulation.return
    }

    // always_comb for (i = 0; i < 3; ++i) begin d[i] = 0;
    //   for (j = i + 1; j < 3; ++j) d[i] |= s[j]; end
    // Initial entry and resume both start the outer loop at 0, so the process
    // loop shares its header: d[0] gets three updates, d[1] two, d[2] one.
    // CHECK-LABEL: simulation.func @process_header
    // CHECK-NOT: cf.cond_br
    // CHECK: %[[D0:[0-9]+]] = simulation.ref.subelement %[[DST:[0-9]+]]{{\[\[}}0{{\]\]}}
    // CHECK-NEXT: simulation.ref.store %{{.*}} to %[[D0]] :
    // CHECK-NEXT: %[[S1:[0-9]+]] = simulation.ref.subelement %[[SRC:[0-9]+]]{{\[\[}}1{{\]\]}}
    // CHECK-NEXT: simulation.ref.load %[[S1]]
    // CHECK: simulation.ref.store %{{.*}} to %[[D0]] :
    // CHECK-NEXT: %[[S2:[0-9]+]] = simulation.ref.subelement %[[SRC]]{{\[\[}}2{{\]\]}}
    // CHECK-NEXT: simulation.ref.load %[[S2]]
    // CHECK: simulation.ref.store %{{.*}} to %[[D0]] :
    // CHECK-NEXT: %[[D1:[0-9]+]] = simulation.ref.subelement %[[DST]]{{\[\[}}1{{\]\]}}
    // CHECK-NEXT: simulation.ref.store %{{.*}} to %[[D1]] :
    // CHECK-NEXT: simulation.ref.load %[[S2]]
    // CHECK: simulation.ref.store %{{.*}} to %[[D1]] :
    // CHECK-NEXT: %[[D2:[0-9]+]] = simulation.ref.subelement %[[DST]]{{\[\[}}2{{\]\]}}
    // CHECK-NEXT: simulation.ref.store %{{.*}} to %[[D2]] :
    // CHECK-NEXT: simulation.suspend.change
    simulation.func @process_header(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 3 : i64} {
      %src = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.unpacked_array<0 : 2 x i8>>
      %dst = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.unpacked_array<0 : 2 x i8>>
      %zero = arith.constant 0 : i8
      %one = arith.constant 1 : i8
      %limit = arith.constant 3 : i8
      cf.br ^outer(%zero : i8)
    ^outer(%i: i8):
      %more = arith.cmpi slt, %i, %limit : i8
      cf.cond_br %more, ^enter, ^wait
    ^enter:
      %next = arith.addi %i, %one : i8
      %d = simulation.ref.array_element %dst[%i] : (!simulation.ref<!simulation.unpacked_array<0 : 2 x i8>>, i8) -> !simulation.ref<i8>
      simulation.ref.store %zero to %d : i8, !simulation.ref<i8>
      cf.br ^inner(%next : i8)
    ^inner(%j: i8):
      %again = arith.cmpi slt, %j, %limit : i8
      cf.cond_br %again, ^body, ^outer(%next : i8)
    ^body:
      %s = simulation.ref.array_element %src[%j] : (!simulation.ref<!simulation.unpacked_array<0 : 2 x i8>>, i8) -> !simulation.ref<i8>
      %v = simulation.ref.load %s : !simulation.ref<i8> -> i8
      %old = simulation.ref.load %d : !simulation.ref<i8> -> i8
      %merged = arith.ori %old, %v : i8
      simulation.ref.store %merged to %d : i8, !simulation.ref<i8>
      %jnext = arith.addi %j, %one : i8
      cf.br ^inner(%jnext : i8)
    ^wait:
      simulation.suspend.change %src to ^resume : !simulation.ref<!simulation.unpacked_array<0 : 2 x i8>>
    ^resume:
      cf.br ^outer(%zero : i8)
    }
  }
}
