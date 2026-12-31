// REQUIRES: z3
// RUN: talos-opt %s --test-talos-scoped-integer-ranges -o /dev/null 2> %t.first
// RUN: talos-opt %s --test-talos-scoped-integer-ranges -o /dev/null 2> %t.second
// RUN: talos-opt %s --test-talos-scoped-integer-ranges -o /dev/null 2> %t.third
// RUN: diff %t.first %t.second
// RUN: diff %t.first %t.third
// RUN: FileCheck %s < %t.first

// These proofs need about as much work as the solver may do. What it finds
// then depends on the order of the known ranges, which is the order of the
// program and thus the same in each run of the compiler.

// CHECK-COUNT-8: sum-{{[0-9]+ .*}} proven=

!array = !simulation.unpacked_array<0 : 15 x i8>
module {
  simulation.design @fact_order {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !array design
    simulation.code_unit.decl 1 in 0 function hierarchy "sum"
    simulation.func @sum(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x0: i16 {simulation.capture_kind = 2 : i32},
        %x1: i16 {simulation.capture_kind = 2 : i32},
        %x2: i16 {simulation.capture_kind = 2 : i32},
        %x3: i16 {simulation.capture_kind = 2 : i32},
        %x4: i16 {simulation.capture_kind = 2 : i32},
        %x5: i16 {simulation.capture_kind = 2 : i32},
        %x6: i16 {simulation.capture_kind = 2 : i32},
        %x7: i16 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %root = simulation.context.storage %ctx[0] : !simulation.ref<!array>
      %one = arith.constant 1 : i16
      %r0 = arith.andi %x0, %one : i16
      %r1 = arith.andi %x1, %one : i16
      %r2 = arith.andi %x2, %one : i16
      %r3 = arith.andi %x3, %one : i16
      %r4 = arith.andi %x4, %one : i16
      %r5 = arith.andi %x5, %one : i16
      %r6 = arith.andi %x6, %one : i16
      %r7 = arith.andi %x7, %one : i16
      %p0 = arith.muli %r0, %r1 : i16
      %q0 = arith.muli %r1, %r0 : i16
      %a0 = arith.muli %r0, %r0 : i16
      %b0 = arith.muli %r1, %r1 : i16
      %ab0 = arith.addi %a0, %b0 : i16
      %pq0 = arith.addi %p0, %q0 : i16
      %d0 = arith.subi %ab0, %pq0 : i16
      %p1 = arith.muli %r2, %r3 : i16
      %q1 = arith.muli %r3, %r2 : i16
      %a1 = arith.muli %r2, %r2 : i16
      %b1 = arith.muli %r3, %r3 : i16
      %ab1 = arith.addi %a1, %b1 : i16
      %pq1 = arith.addi %p1, %q1 : i16
      %d1 = arith.subi %ab1, %pq1 : i16
      %p2 = arith.muli %r4, %r5 : i16
      %q2 = arith.muli %r5, %r4 : i16
      %a2 = arith.muli %r4, %r4 : i16
      %b2 = arith.muli %r5, %r5 : i16
      %ab2 = arith.addi %a2, %b2 : i16
      %pq2 = arith.addi %p2, %q2 : i16
      %d2 = arith.subi %ab2, %pq2 : i16
      %p3 = arith.muli %r6, %r7 : i16
      %q3 = arith.muli %r7, %r6 : i16
      %a3 = arith.muli %r6, %r6 : i16
      %b3 = arith.muli %r7, %r7 : i16
      %ab3 = arith.addi %a3, %b3 : i16
      %pq3 = arith.addi %p3, %q3 : i16
      %d3 = arith.subi %ab3, %pq3 : i16
      %s1 = arith.addi %d0, %d1 : i16
      %s2 = arith.addi %s1, %d2 : i16
      %s3 = arith.addi %s2, %d3 : i16
      %e7 = simulation.ref.array_element %root[%s3] {test.scoped = "sum-7", test.prove_bounds = array<i64: 0, 7>} : (!simulation.ref<!array>, i16) -> !simulation.ref<i8>
      %e14 = simulation.ref.array_element %root[%s3] {test.scoped = "sum-14", test.prove_bounds = array<i64: 0, 14>} : (!simulation.ref<!array>, i16) -> !simulation.ref<i8>
      %e20 = simulation.ref.array_element %root[%s3] {test.scoped = "sum-20", test.prove_bounds = array<i64: 0, 20>} : (!simulation.ref<!array>, i16) -> !simulation.ref<i8>
      %e30 = simulation.ref.array_element %root[%s3] {test.scoped = "sum-30", test.prove_bounds = array<i64: 0, 30>} : (!simulation.ref<!array>, i16) -> !simulation.ref<i8>
      %e45 = simulation.ref.array_element %root[%s3] {test.scoped = "sum-45", test.prove_bounds = array<i64: 0, 45>} : (!simulation.ref<!array>, i16) -> !simulation.ref<i8>
      %e60 = simulation.ref.array_element %root[%s3] {test.scoped = "sum-60", test.prove_bounds = array<i64: 0, 60>} : (!simulation.ref<!array>, i16) -> !simulation.ref<i8>
      %e80 = simulation.ref.array_element %root[%s3] {test.scoped = "sum-80", test.prove_bounds = array<i64: 0, 80>} : (!simulation.ref<!array>, i16) -> !simulation.ref<i8>
      %e100 = simulation.ref.array_element %root[%s3] {test.scoped = "sum-100", test.prove_bounds = array<i64: 0, 100>} : (!simulation.ref<!array>, i16) -> !simulation.ref<i8>
      simulation.return
    }
  }
}
