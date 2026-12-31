// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=off}))' | FileCheck %s

// IEEE 1800-2023 10.3.2, 11.5.3. Each assignment reads two parts of an object.
// The wait splits into a view per part when the design writes bits between them
// on their own and never writes both parts at once; otherwise it keeps one view.
!l4 = !simulation.logic<4>
!l32 = !simulation.logic<32>
!l200 = !simulation.logic<200>
!words = !simulation.packed_array<0 : 7 x !l32>
!fields = !simulation.packed_struct<[#simulation.field<name = "a", type = !l4, ordinal = 0, packedOffset = 8>, #simulation.field<name = "b", type = !l4, ordinal = 1, packedOffset = 4>, #simulation.field<name = "c", type = !l4, ordinal = 2, packedOffset = 0>]>
!array = !simulation.unpacked_array<0 : 3 x i8>
!record = !simulation.unpacked_struct<[#simulation.field<name = "a", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i8, ordinal = 1, packedOffset = 0>, #simulation.field<name = "c", type = !l4, ordinal = 2, packedOffset = 0>]>
!matrix = !simulation.unpacked_array<0 : 1 x !array>

module {
  simulation.design @apart {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l200 design
    simulation.storage.decl 1 in 0 : i200 design
    simulation.storage.decl 2 in 0 : !words design
    simulation.storage.decl 3 in 0 : !fields design
    simulation.storage.decl 4 in 0 : !array design
    simulation.storage.decl 5 in 0 : !record design
    simulation.storage.decl 6 in 0 : !matrix design
    simulation.storage.decl 7 in 0 : i200 design
    simulation.storage.decl 8 in 0 : i200 design
    simulation.storage.decl 9 in 0 : i200 design
    simulation.storage.decl 10 in 0 : i200 design
    simulation.storage.decl 11 in 0 : i32 design
    simulation.storage.decl 12 in 0 : i32 design
    simulation.storage.decl 13 in 0 : i32 design
    simulation.storage.decl 14 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 initial hierarchy "w"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "l"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "s"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "k"

    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %0 = simulation.spawn @writer(%c) : !simulation.context -> !simulation.process
      %1 = simulation.spawn @logic(%c) : !simulation.context -> !simulation.process
      %2 = simulation.spawn @split_others(%c) : !simulation.context -> !simulation.process
      %3 = simulation.spawn @across(%c) : !simulation.context -> !simulation.process
      %4 = simulation.spawn @keep_others(%c) : !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @writer(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %z4 = arith.constant 0 : i4
      %z8 = arith.constant 0 : i8
      %zl4 = simulation.logic.constant 0 : i4, 0 : i4 : !l4
      %zl32 = simulation.logic.constant 0 : i32, 0 : i32 : !l32
      %w = simulation.context.storage %c[11] : !simulation.ref<i32>
      %idx = simulation.ref.load %w : !simulation.ref<i32> -> i32
      // 0..6: writes strictly between the two watched parts.
      %o0 = simulation.context.storage %c[0] : !simulation.ref<!l200>
      %r0 = simulation.ref.extract %o0 from 64 : !simulation.ref<!l200> -> !simulation.ref<!l4>
      simulation.ref.store %zl4 to %r0 : !l4, !simulation.ref<!l4>
      %o1 = simulation.context.storage %c[1] : !simulation.ref<i200>
      %r1 = simulation.ref.extract %o1 from 64 : !simulation.ref<i200> -> !simulation.ref<i4>
      simulation.ref.store %z4 to %r1 : i4, !simulation.ref<i4>
      %o2 = simulation.context.storage %c[2] : !simulation.ref<!words>
      %r2 = simulation.ref.subelement %o2[[2]] : !simulation.ref<!words> -> !simulation.ref<!l32>
      simulation.ref.store %zl32 to %r2 : !l32, !simulation.ref<!l32>
      %o3 = simulation.context.storage %c[3] : !simulation.ref<!fields>
      %r3 = simulation.ref.subelement %o3[[1]] : !simulation.ref<!fields> -> !simulation.ref<!l4>
      simulation.ref.store %zl4 to %r3 : !l4, !simulation.ref<!l4>
      %o4 = simulation.context.storage %c[4] : !simulation.ref<!array>
      %r4 = simulation.ref.subelement %o4[[1]] : !simulation.ref<!array> -> !simulation.ref<i8>
      simulation.ref.store %z8 to %r4 : i8, !simulation.ref<i8>
      %o5 = simulation.context.storage %c[5] : !simulation.ref<!record>
      %r5 = simulation.ref.subelement %o5[[1]] : !simulation.ref<!record> -> !simulation.ref<i8>
      simulation.ref.store %z8 to %r5 : i8, !simulation.ref<i8>
      %o6 = simulation.context.storage %c[6] : !simulation.ref<!matrix>
      %r6 = simulation.ref.subelement %o6[[1, 0]] : !simulation.ref<!matrix> -> !simulation.ref<i8>
      simulation.ref.store %z8 to %r6 : i8, !simulation.ref<i8>
      // 7: spans both parts; 8: dynamic index; 9: overlaps upper part; 10: gap unwritten.
      %o7 = simulation.context.storage %c[7] : !simulation.ref<i200>
      %r7a = simulation.ref.extract %o7 from 64 : !simulation.ref<i200> -> !simulation.ref<i4>
      simulation.ref.store %z4 to %r7a : i4, !simulation.ref<i4>
      %r7b = simulation.ref.extract %o7 from 0 : !simulation.ref<i200> -> !simulation.ref<i134>
      %z134 = arith.constant 0 : i134
      simulation.ref.store %z134 to %r7b : i134, !simulation.ref<i134>
      %o8 = simulation.context.storage %c[8] : !simulation.ref<i200>
      %r8a = simulation.ref.extract %o8 from 64 : !simulation.ref<i200> -> !simulation.ref<i4>
      simulation.ref.store %z4 to %r8a : i4, !simulation.ref<i4>
      %r8b = simulation.ref.dyn_extract %o8 from %idx : (!simulation.ref<i200>, i32) -> !simulation.ref<i4>
      simulation.ref.store %z4 to %r8b : i4, !simulation.ref<i4>
      %o9 = simulation.context.storage %c[9] : !simulation.ref<i200>
      %r9 = simulation.ref.extract %o9 from 120 : !simulation.ref<i200> -> !simulation.ref<i20>
      %z20 = arith.constant 0 : i20
      simulation.ref.store %z20 to %r9 : i20, !simulation.ref<i20>
      %o10 = simulation.context.storage %c[10] : !simulation.ref<i200>
      %r10 = simulation.ref.extract %o10 from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      simulation.ref.store %z4 to %r10 : i4, !simulation.ref<i4>
      simulation.return
    }

    // 4-state wide vector: suspend.change splits into two logic<4> views.
    // CHECK-LABEL: simulation.func private @logic(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[0]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[A:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: %[[C:.*]] = simulation.ref.extract %[[O]] from 130 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: simulation.suspend.any %[[A]], %[[C]] edges [0, 0] to
    simulation.func private @logic(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      %o = simulation.context.storage %c[0] : !simulation.ref<!l200>
      %out = simulation.context.storage %c[11] : !simulation.ref<i32>
      cf.br ^b
    ^b:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<!l200> -> !simulation.ref<!l4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<!l4> -> !l4
      %b0 = simulation.logic.to_bits %v0 : !l4 -> i4
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<!l200> -> !simulation.ref<!l4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<!l4> -> !l4
      %b1 = simulation.logic.to_bits %v1 : !l4 -> i4
      %x = arith.xori %b0, %b1 : i4
      %s = arith.extui %x : i4 to i32
      simulation.ref.store %s to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^b : !simulation.ref<!l200>
    }

    // 2-state i200, packed array, packed struct, unpacked array, unpacked struct, nested array: each splits into two views.
    // CHECK-LABEL: simulation.func private @split_others(
    // CHECK: %[[O1:.*]] = simulation.context.storage %arg0[1]
    // CHECK: %[[O2:.*]] = simulation.context.storage %arg0[2]
    // CHECK: %[[O3:.*]] = simulation.context.storage %arg0[3]
    // CHECK: %[[O4:.*]] = simulation.context.storage %arg0[4]
    // CHECK: %[[O5:.*]] = simulation.context.storage %arg0[5]
    // CHECK: %[[O6:.*]] = simulation.context.storage %arg0[6]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[B0:.*]] = simulation.ref.extract %[[O1]] from 4 {{.*}} -> !simulation.ref<i4>
    // CHECK-NEXT: %[[B1:.*]] = simulation.ref.extract %[[O1]] from 130 {{.*}} -> !simulation.ref<i4>
    // CHECK-NEXT: %[[W0:.*]] = simulation.ref.extract %[[O2]] from 128 {{.*}} -> !simulation.ref<!simulation.logic<32>>
    // CHECK-NEXT: %[[W1:.*]] = simulation.ref.extract %[[O2]] from 192 {{.*}} -> !simulation.ref<!simulation.logic<32>>
    // CHECK-NEXT: %[[F0:.*]] = simulation.ref.extract %[[O3]] from 0 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: %[[F1:.*]] = simulation.ref.extract %[[O3]] from 8 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: %[[A0:.*]] = simulation.ref.subelement %[[O4]]{{\[\[}}0]]
    // CHECK-NEXT: %[[A1:.*]] = simulation.ref.subelement %[[O4]]{{\[\[}}2]]
    // CHECK-NEXT: %[[R0:.*]] = simulation.ref.subelement %[[O5]]{{\[\[}}0]]
    // CHECK-NEXT: %[[R1:.*]] = simulation.ref.subelement %[[O5]]{{\[\[}}2]]
    // CHECK-NEXT: %[[M0:.*]] = simulation.ref.subelement %[[O6]]{{\[\[}}0, 3]]
    // CHECK-NEXT: %[[M1:.*]] = simulation.ref.subelement %[[O6]]{{\[\[}}1, 1]]
    // CHECK-NEXT: simulation.suspend.any %[[B0]], %[[B1]], %[[W0]], %[[W1]], %[[F0]], %[[F1]], %[[A0]], %[[A1]], %[[R0]], %[[R1]], %[[M0]], %[[M1]] edges [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0] to
    simulation.func private @split_others(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      %o1 = simulation.context.storage %c[1] : !simulation.ref<i200>
      %o2 = simulation.context.storage %c[2] : !simulation.ref<!words>
      %o3 = simulation.context.storage %c[3] : !simulation.ref<!fields>
      %o4 = simulation.context.storage %c[4] : !simulation.ref<!array>
      %o5 = simulation.context.storage %c[5] : !simulation.ref<!record>
      %o6 = simulation.context.storage %c[6] : !simulation.ref<!matrix>
      %out = simulation.context.storage %c[12] : !simulation.ref<i32>
      cf.br ^b
    ^b:
      %b0r = simulation.ref.extract %o1 from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %b0 = simulation.ref.load %b0r : !simulation.ref<i4> -> i4
      %b1r = simulation.ref.extract %o1 from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %b1 = simulation.ref.load %b1r : !simulation.ref<i4> -> i4
      %w0r = simulation.ref.subelement %o2[[1]] : !simulation.ref<!words> -> !simulation.ref<!l32>
      %w0 = simulation.ref.load %w0r : !simulation.ref<!l32> -> !l32
      %w0b = simulation.logic.to_bits %w0 : !l32 -> i32
      %w1r = simulation.ref.subelement %o2[[3]] : !simulation.ref<!words> -> !simulation.ref<!l32>
      %w1 = simulation.ref.load %w1r : !simulation.ref<!l32> -> !l32
      %w1b = simulation.logic.to_bits %w1 : !l32 -> i32
      %f0r = simulation.ref.subelement %o3[[0]] : !simulation.ref<!fields> -> !simulation.ref<!l4>
      %f0 = simulation.ref.load %f0r : !simulation.ref<!l4> -> !l4
      %f0b = simulation.logic.to_bits %f0 : !l4 -> i4
      %f1r = simulation.ref.subelement %o3[[2]] : !simulation.ref<!fields> -> !simulation.ref<!l4>
      %f1 = simulation.ref.load %f1r : !simulation.ref<!l4> -> !l4
      %f1b = simulation.logic.to_bits %f1 : !l4 -> i4
      %a0r = simulation.ref.subelement %o4[[0]] : !simulation.ref<!array> -> !simulation.ref<i8>
      %a0 = simulation.ref.load %a0r : !simulation.ref<i8> -> i8
      %a1r = simulation.ref.subelement %o4[[2]] : !simulation.ref<!array> -> !simulation.ref<i8>
      %a1 = simulation.ref.load %a1r : !simulation.ref<i8> -> i8
      %r0r = simulation.ref.subelement %o5[[0]] : !simulation.ref<!record> -> !simulation.ref<i8>
      %r0 = simulation.ref.load %r0r : !simulation.ref<i8> -> i8
      %r1r = simulation.ref.subelement %o5[[2]] : !simulation.ref<!record> -> !simulation.ref<!l4>
      %r1 = simulation.ref.load %r1r : !simulation.ref<!l4> -> !l4
      %r1b = simulation.logic.to_bits %r1 : !l4 -> i4
      %m0r = simulation.ref.subelement %o6[[0, 3]] : !simulation.ref<!matrix> -> !simulation.ref<i8>
      %m0 = simulation.ref.load %m0r : !simulation.ref<i8> -> i8
      %m1r = simulation.ref.subelement %o6[[1, 1]] : !simulation.ref<!matrix> -> !simulation.ref<i8>
      %m1 = simulation.ref.load %m1r : !simulation.ref<i8> -> i8
      %s0 = arith.xori %b0, %b1 : i4
      %s1 = arith.xori %f0b, %f1b : i4
      %s2 = arith.xori %s0, %s1 : i4
      %s3 = arith.xori %s2, %r1b : i4
      %s4 = arith.extui %s3 : i4 to i32
      %t0 = arith.xori %a0, %a1 : i8
      %t1 = arith.xori %r0, %m0 : i8
      %t2 = arith.xori %t0, %t1 : i8
      %t3 = arith.xori %t2, %m1 : i8
      %t4 = arith.extui %t3 : i8 to i32
      %u0 = arith.xori %w0b, %w1b : i32
      %u1 = arith.xori %u0, %s4 : i32
      %u2 = arith.xori %u1, %t4 : i32
      simulation.ref.store %u2 to %out : i32, !simulation.ref<i32>
      simulation.suspend.any %o1, %o2, %o3, %o4, %o5, %o6 edges [0, 0, 0, 0, 0, 0] to ^b : !simulation.ref<i200>, !simulation.ref<!words>, !simulation.ref<!fields>, !simulation.ref<!array>, !simulation.ref<!record>, !simulation.ref<!matrix>
    }

    // Negative: one write spans both parts, so suspend.change keeps one i130 view.
    // CHECK-LABEL: simulation.func private @across(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[7]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[V:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: simulation.suspend.change %[[V]] to
    simulation.func private @across(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      %o = simulation.context.storage %c[7] : !simulation.ref<i200>
      %out = simulation.context.storage %c[13] : !simulation.ref<i32>
      cf.br ^b
    ^b:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i4> -> i4
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i4> -> i4
      %x = arith.xori %v0, %v1 : i4
      %s = arith.extui %x : i4 to i32
      simulation.ref.store %s to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^b : !simulation.ref<i200>
    }

    // Negative: dynamic indexed write (8), write overlapping a part (9), and unwritten gap (10) each keep one i130 view.
    // CHECK-LABEL: simulation.func private @keep_others(
    // CHECK: %[[O8:.*]] = simulation.context.storage %arg0[8]
    // CHECK: %[[O9:.*]] = simulation.context.storage %arg0[9]
    // CHECK: %[[O10:.*]] = simulation.context.storage %arg0[10]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[V8:.*]] = simulation.ref.extract %[[O8]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: %[[V9:.*]] = simulation.ref.extract %[[O9]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: %[[V10:.*]] = simulation.ref.extract %[[O10]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: simulation.suspend.any %[[V8]], %[[V9]], %[[V10]] edges [0, 0, 0] to
    simulation.func private @keep_others(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> {
      %o8 = simulation.context.storage %c[8] : !simulation.ref<i200>
      %o9 = simulation.context.storage %c[9] : !simulation.ref<i200>
      %o10 = simulation.context.storage %c[10] : !simulation.ref<i200>
      %out = simulation.context.storage %c[14] : !simulation.ref<i32>
      cf.br ^b
    ^b:
      %a0 = simulation.ref.extract %o8 from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v0 = simulation.ref.load %a0 : !simulation.ref<i4> -> i4
      %a1 = simulation.ref.extract %o8 from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1 = simulation.ref.load %a1 : !simulation.ref<i4> -> i4
      %b0 = simulation.ref.extract %o9 from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v2 = simulation.ref.load %b0 : !simulation.ref<i4> -> i4
      %b1 = simulation.ref.extract %o9 from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v3 = simulation.ref.load %b1 : !simulation.ref<i4> -> i4
      %c0 = simulation.ref.extract %o10 from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v4 = simulation.ref.load %c0 : !simulation.ref<i4> -> i4
      %c1 = simulation.ref.extract %o10 from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v5 = simulation.ref.load %c1 : !simulation.ref<i4> -> i4
      %x0 = arith.xori %v0, %v1 : i4
      %x1 = arith.xori %v2, %v3 : i4
      %x2 = arith.xori %v4, %v5 : i4
      %x3 = arith.xori %x0, %x1 : i4
      %x4 = arith.xori %x3, %x2 : i4
      %s = arith.extui %x4 : i4 to i32
      simulation.ref.store %s to %out : i32, !simulation.ref<i32>
      simulation.suspend.any %o8, %o9, %o10 edges [0, 0, 0] to ^b : !simulation.ref<i200>, !simulation.ref<i200>, !simulation.ref<i200>
    }
  }
}
