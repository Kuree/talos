// RUN: talos-opt %s --test-talos-steady-unknown -o /dev/null 2>&1 | FileCheck %s

// Dynamic logical shifts fill vacated positions with known zeros for any
// positive shift amount, so shifting an all-X value by a non-constant known
// amount can produce known bits. Arithmetic right shift replicates the sign
// bit, so an all-X value stays all-X (IEEE 1800-2023 11.4.10).

!c = !simulation.context
!l4 = !simulation.logic<4>
!r4 = !simulation.ref<!l4>
module {
  simulation.design @shift_dynamic {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l4 design
    simulation.storage.decl 1 in 0 : !l4 design
    simulation.storage.decl 2 in 0 : !l4 design
    simulation.storage.decl 3 in 0 : i4 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.comb"
    simulation.func @comb(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %leftOut = simulation.context.storage %ctx[0] : !r4
      %rightOut = simulation.context.storage %ctx[1] : !r4
      %arithOut = simulation.context.storage %ctx[2] : !r4
      %amtRef = simulation.context.storage %ctx[3] : !simulation.ref<i4>
      %amt = simulation.ref.load %amtRef : !simulation.ref<i4> -> i4
      %allX = simulation.logic.constant 0 : i4, -1 : i4 : !l4
      %sl = simulation.logic.shift left %allX by %amt : (!l4, i4) -> !l4
      %sr = simulation.logic.shift right %allX by %amt : (!l4, i4) -> !l4
      %sra = simulation.logic.shift right_arith %allX by %amt : (!l4, i4) -> !l4
      simulation.ref.store %sl to %leftOut : !l4, !r4
      simulation.ref.store %sr to %rightOut : !l4, !r4
      simulation.ref.store %sra to %arithOut : !l4, !r4
      simulation.return
    }
  }
}

// CHECK-LABEL: steady-unknown @shift_dynamic
// CHECK-NEXT: root 2: [0,4)
// CHECK-NOT: root
