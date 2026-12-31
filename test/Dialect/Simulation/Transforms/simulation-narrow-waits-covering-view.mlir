// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=off}))' | FileCheck %s

// Each process reads two separate parts of every object; the wait keeps one
// smallest covering view per object (IEEE 1800-2023 9.2.2.2.1, 10.3.2, 11.5.3).
!c = !simulation.context
!p = !simulation.process
!l1 = !simulation.logic<1>
!l4 = !simulation.logic<4>
!l32 = !simulation.logic<32>
!l200 = !simulation.logic<200>
!r4 = !simulation.ref<i4>
!r8 = !simulation.ref<i8>
!rl4 = !simulation.ref<!l4>
!rl32 = !simulation.ref<!l32>
!rl200 = !simulation.ref<!l200>
!ri200 = !simulation.ref<i200>
!words = !simulation.packed_array<0 : 7 x !l32>
!fields = !simulation.packed_struct<[#simulation.field<name = "a", type = !l32, ordinal = 0, packedOffset = 12>, #simulation.field<name = "b", type = !l4, ordinal = 1, packedOffset = 8>, #simulation.field<name = "c", type = !l4, ordinal = 2, packedOffset = 4>, #simulation.field<name = "d", type = !l4, ordinal = 3, packedOffset = 0>]>
!either = !simulation.packed_union<fields = [#simulation.field<name = "x", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "y", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
!array = !simulation.unpacked_array<0 : 3 x i8>
!inner = !simulation.unpacked_struct<[#simulation.field<name = "a", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i8, ordinal = 1, packedOffset = 0>, #simulation.field<name = "c", type = i8, ordinal = 2, packedOffset = 0>]>
!record = !simulation.unpacked_struct<[#simulation.field<name = "a", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !inner, ordinal = 1, packedOffset = 0>, #simulation.field<name = "c", type = i8, ordinal = 2, packedOffset = 0>]>
!matrix = !simulation.unpacked_array<0 : 1 x !array>
!share = !simulation.unpacked_union<fields = [#simulation.field<name = "x", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "y", type = i8, ordinal = 1, packedOffset = 0>], isTagged = false>
!tagged = !simulation.unpacked_union<fields = [#simulation.field<name = "x", type = !inner, ordinal = 0, packedOffset = 0>, #simulation.field<name = "y", type = i8, ordinal = 1, packedOffset = 0>], isTagged = true>
!holder = !simulation.unpacked_struct<[#simulation.field<name = "a", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !share, ordinal = 1, packedOffset = 0>]>
module {
  simulation.design @parts {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l200 design
    simulation.storage.decl 1 in 0 : i200 design
    simulation.storage.decl 2 in 0 : !words design
    simulation.storage.decl 3 in 0 : !fields design
    simulation.storage.decl 4 in 0 : !either design
    simulation.storage.decl 5 in 0 : !array design
    simulation.storage.decl 6 in 0 : !record design
    simulation.storage.decl 7 in 0 : !matrix design
    simulation.storage.decl 8 in 0 : !tagged design
    simulation.storage.decl 9 in 0 : !holder design
    simulation.storage.decl 10 in 0 : i8 design
    simulation.storage.decl 11 in 0 : i8 design
    simulation.storage.decl 12 in 0 : !l4 design
    simulation.net.decl 0 in 0 : !l200 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "p"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "n"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @procedure(%c) : !c -> !p
      %p1 = simulation.spawn @assignment(%c) : !c -> !p
      %p2 = simulation.spawn @net(%c) : !c -> !p
      simulation.return
    }
    // Whole-body proof sees only the low byte of each word (72b) and does not look into unpacked unions.
    // CHECK-LABEL: simulation.func private @procedure(
    // CHECK: %[[O0:.*]] = simulation.context.storage %arg0[0]
    // CHECK: %[[O1:.*]] = simulation.context.storage %arg0[1]
    // CHECK: %[[O2:.*]] = simulation.context.storage %arg0[2]
    // CHECK: %[[O3:.*]] = simulation.context.storage %arg0[3]
    // CHECK: %[[O4:.*]] = simulation.context.storage %arg0[4]
    // CHECK: %[[O5:.*]] = simulation.context.storage %arg0[5]
    // CHECK: %[[O6:.*]] = simulation.context.storage %arg0[6]
    // CHECK: %[[O7:.*]] = simulation.context.storage %arg0[7]
    // CHECK: simulation.ref.store
    // CHECK: %[[V0:.*]] = simulation.ref.extract %[[O0]] from 4 {{.*}} -> !simulation.ref<!simulation.logic<130>>
    // CHECK-NEXT: %[[V1:.*]] = simulation.ref.extract %[[O1]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: %[[V2:.*]] = simulation.ref.extract %[[O2]] from 128 {{.*}} -> !simulation.ref<!simulation.logic<72>>
    // CHECK-NEXT: %[[V3:.*]] = simulation.ref.extract %[[O3]] from 0 {{.*}} -> !simulation.ref<!simulation.logic<12>>
    // CHECK-NEXT: %[[V4:.*]] = simulation.ref.extract %[[O4]] from 0 {{.*}} -> !simulation.ref<i12>
    // CHECK-NEXT: %[[V6:.*]] = simulation.ref.subelement %[[O6]]{{\[\[}}1]]
    // CHECK-NEXT: %[[V7:.*]] = simulation.ref.subelement %[[O7]]{{\[\[}}1]]
    // CHECK-NEXT: simulation.suspend.any %[[V0]], %[[V1]], %[[V2]], %[[V3]], %[[V4]], %[[O5]], %[[V6]], %[[V7]] edges [0, 0, 0, 0, 0, 0, 0, 0] to
    simulation.func private @procedure(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %o0 = simulation.context.storage %c[0] : !rl200
      %o1 = simulation.context.storage %c[1] : !ri200
      %o2 = simulation.context.storage %c[2] : !simulation.ref<!words>
      %o3 = simulation.context.storage %c[3] : !simulation.ref<!fields>
      %o4 = simulation.context.storage %c[4] : !simulation.ref<!either>
      %o5 = simulation.context.storage %c[5] : !simulation.ref<!array>
      %o6 = simulation.context.storage %c[6] : !simulation.ref<!record>
      %o7 = simulation.context.storage %c[7] : !simulation.ref<!matrix>
      %out = simulation.context.storage %c[10] : !r8
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      %r0 = simulation.ref.extract %o0 from 4 : !rl200 -> !rl4
      %v0 = simulation.ref.load %r0 : !rl4 -> !l4
      %r1 = simulation.ref.extract %o0 from 130 : !rl200 -> !rl4
      %v1 = simulation.ref.load %r1 : !rl4 -> !l4
      %l0 = simulation.logic.binary xor %v0, %v1 : !l4
      %r6 = simulation.ref.subelement %o3[[1]] : !simulation.ref<!fields> -> !rl4
      %v6 = simulation.ref.load %r6 : !rl4 -> !l4
      %l1 = simulation.logic.binary xor %l0, %v6 : !l4
      %r7 = simulation.ref.subelement %o3[[3]] : !simulation.ref<!fields> -> !rl4
      %v7 = simulation.ref.load %r7 : !rl4 -> !l4
      %l2 = simulation.logic.binary xor %l1, %v7 : !l4
      %b0 = simulation.logic.to_bits %l2 : !l4 -> i4
      %r2 = simulation.ref.extract %o1 from 4 : !ri200 -> !r4
      %v2 = simulation.ref.load %r2 : !r4 -> i4
      %n2 = arith.xori %b0, %v2 : i4
      %r3 = simulation.ref.extract %o1 from 130 : !ri200 -> !r4
      %v3 = simulation.ref.load %r3 : !r4 -> i4
      %n3 = arith.xori %n2, %v3 : i4
      %r8 = simulation.ref.extract %o4 from 0 : !simulation.ref<!either> -> !r4
      %v8 = simulation.ref.load %r8 : !r4 -> i4
      %n6 = arith.xori %n3, %v8 : i4
      %r9 = simulation.ref.extract %o4 from 8 : !simulation.ref<!either> -> !r4
      %v9 = simulation.ref.load %r9 : !r4 -> i4
      %n7 = arith.xori %n6, %v9 : i4
      %s0 = arith.extui %n7 : i4 to i8
      %r4 = simulation.ref.subelement %o2[[1]] : !simulation.ref<!words> -> !rl32
      %v4 = simulation.ref.load %r4 : !rl32 -> !l32
      %r5 = simulation.ref.subelement %o2[[3]] : !simulation.ref<!words> -> !rl32
      %v5 = simulation.ref.load %r5 : !rl32 -> !l32
      %w4 = simulation.logic.binary xor %v4, %v5 : !l32
      %b4 = simulation.logic.to_bits %w4 : !l32 -> i32
      %x4 = arith.trunci %b4 : i32 to i8
      %s2 = arith.xori %s0, %x4 : i8
      %r10 = simulation.ref.subelement %o5[[1]] : !simulation.ref<!array> -> !r8
      %v10 = simulation.ref.load %r10 : !r8 -> i8
      %s3 = arith.xori %s2, %v10 : i8
      %r11 = simulation.ref.subelement %o5[[2]] : !simulation.ref<!array> -> !r8
      %v11 = simulation.ref.load %r11 : !r8 -> i8
      %s4 = arith.xori %s3, %v11 : i8
      %r12 = simulation.ref.subelement %o6[[1, 0]] : !simulation.ref<!record> -> !r8
      %v12 = simulation.ref.load %r12 : !r8 -> i8
      %s5 = arith.xori %s4, %v12 : i8
      %r13 = simulation.ref.subelement %o6[[1, 2]] : !simulation.ref<!record> -> !r8
      %v13 = simulation.ref.load %r13 : !r8 -> i8
      %s6 = arith.xori %s5, %v13 : i8
      %r14 = simulation.ref.subelement %o7[[1, 0]] : !simulation.ref<!matrix> -> !r8
      %v14 = simulation.ref.load %r14 : !r8 -> i8
      %s7 = arith.xori %s6, %v14 : i8
      %r15 = simulation.ref.subelement %o7[[1, 2]] : !simulation.ref<!matrix> -> !r8
      %v15 = simulation.ref.load %r15 : !r8 -> i8
      %s8 = arith.xori %s7, %v15 : i8
      %eq = arith.cmpi eq, %s8, %z : i8
      cf.cond_br %eq, ^st(%z : i8), ^st(%s8 : i8)
    ^st(%nx: i8):
      simulation.ref.store %nx to %out : i8, !r8
      simulation.suspend.any %o0, %o1, %o2, %o3, %o4, %o5, %o6, %o7 edges [0, 0, 0, 0, 0, 0, 0, 0] to ^b : !rl200, !ri200, !simulation.ref<!words>, !simulation.ref<!fields>, !simulation.ref<!either>, !simulation.ref<!array>, !simulation.ref<!record>, !simulation.ref<!matrix>
    }
    // CHECK-LABEL: simulation.func private @assignment(
    // CHECK: %[[O0:.*]] = simulation.context.storage %arg0[0]
    // CHECK: %[[O1:.*]] = simulation.context.storage %arg0[1]
    // CHECK: %[[O2:.*]] = simulation.context.storage %arg0[2]
    // CHECK: %[[O3:.*]] = simulation.context.storage %arg0[3]
    // CHECK: %[[O4:.*]] = simulation.context.storage %arg0[4]
    // CHECK: %[[O5:.*]] = simulation.context.storage %arg0[5]
    // CHECK: %[[O6:.*]] = simulation.context.storage %arg0[6]
    // CHECK: %[[O7:.*]] = simulation.context.storage %arg0[7]
    // CHECK: %[[O8:.*]] = simulation.context.storage %arg0[8]
    // CHECK: %[[O9:.*]] = simulation.context.storage %arg0[9]
    // CHECK: simulation.ref.store
    // CHECK: %[[V0:.*]] = simulation.ref.extract %[[O0]] from 4 {{.*}} -> !simulation.ref<!simulation.logic<130>>
    // CHECK-NEXT: %[[V1:.*]] = simulation.ref.extract %[[O1]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: %[[V2:.*]] = simulation.ref.extract %[[O2]] from 128 {{.*}} -> !simulation.ref<!simulation.logic<96>>
    // CHECK-NEXT: %[[V3:.*]] = simulation.ref.extract %[[O3]] from 0 {{.*}} -> !simulation.ref<!simulation.logic<12>>
    // CHECK-NEXT: %[[V4:.*]] = simulation.ref.extract %[[O4]] from 0 {{.*}} -> !simulation.ref<i12>
    // CHECK-NEXT: %[[V6:.*]] = simulation.ref.subelement %[[O6]]{{\[\[}}1]]
    // CHECK-NEXT: %[[V7:.*]] = simulation.ref.subelement %[[O7]]{{\[\[}}1]]
    // CHECK-NEXT: %[[X:.*]] = simulation.ref.subelement %[[O9]]{{\[\[}}1, 0]]
    // CHECK-NEXT: %[[V9:.*]] = simulation.ref.extract %[[X]] from 0 {{.*}} -> !simulation.ref<i24>
    // CHECK-NEXT: simulation.suspend.any %[[V0]], %[[V1]], %[[V2]], %[[V3]], %[[V4]], %[[O5]], %[[V6]], %[[V7]], %[[O8]], %[[V9]] edges [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] to
    simulation.func private @assignment(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      %o0 = simulation.context.storage %c[0] : !rl200
      %o1 = simulation.context.storage %c[1] : !ri200
      %o2 = simulation.context.storage %c[2] : !simulation.ref<!words>
      %o3 = simulation.context.storage %c[3] : !simulation.ref<!fields>
      %o4 = simulation.context.storage %c[4] : !simulation.ref<!either>
      %o5 = simulation.context.storage %c[5] : !simulation.ref<!array>
      %o6 = simulation.context.storage %c[6] : !simulation.ref<!record>
      %o7 = simulation.context.storage %c[7] : !simulation.ref<!matrix>
      %o8 = simulation.context.storage %c[8] : !simulation.ref<!tagged>
      %o9 = simulation.context.storage %c[9] : !simulation.ref<!holder>
      %out = simulation.context.storage %c[11] : !r8
      cf.br ^b
    ^b:
      %r0 = simulation.ref.extract %o0 from 4 : !rl200 -> !rl4
      %v0 = simulation.ref.load %r0 : !rl4 -> !l4
      %r1 = simulation.ref.extract %o0 from 130 : !rl200 -> !rl4
      %v1 = simulation.ref.load %r1 : !rl4 -> !l4
      %l0 = simulation.logic.binary xor %v0, %v1 : !l4
      %r6 = simulation.ref.subelement %o3[[1]] : !simulation.ref<!fields> -> !rl4
      %v6 = simulation.ref.load %r6 : !rl4 -> !l4
      %l1 = simulation.logic.binary xor %l0, %v6 : !l4
      %r7 = simulation.ref.subelement %o3[[3]] : !simulation.ref<!fields> -> !rl4
      %v7 = simulation.ref.load %r7 : !rl4 -> !l4
      %l2 = simulation.logic.binary xor %l1, %v7 : !l4
      %b0 = simulation.logic.to_bits %l2 : !l4 -> i4
      %r2 = simulation.ref.extract %o1 from 4 : !ri200 -> !r4
      %v2 = simulation.ref.load %r2 : !r4 -> i4
      %n2 = arith.xori %b0, %v2 : i4
      %r3 = simulation.ref.extract %o1 from 130 : !ri200 -> !r4
      %v3 = simulation.ref.load %r3 : !r4 -> i4
      %n3 = arith.xori %n2, %v3 : i4
      %r8 = simulation.ref.extract %o4 from 0 : !simulation.ref<!either> -> !r4
      %v8 = simulation.ref.load %r8 : !r4 -> i4
      %n6 = arith.xori %n3, %v8 : i4
      %r9 = simulation.ref.extract %o4 from 8 : !simulation.ref<!either> -> !r4
      %v9 = simulation.ref.load %r9 : !r4 -> i4
      %n7 = arith.xori %n6, %v9 : i4
      %s0 = arith.extui %n7 : i4 to i8
      %r4 = simulation.ref.subelement %o2[[1]] : !simulation.ref<!words> -> !rl32
      %v4 = simulation.ref.load %r4 : !rl32 -> !l32
      %r5 = simulation.ref.subelement %o2[[3]] : !simulation.ref<!words> -> !rl32
      %v5 = simulation.ref.load %r5 : !rl32 -> !l32
      %w4 = simulation.logic.binary xor %v4, %v5 : !l32
      %b4 = simulation.logic.to_bits %w4 : !l32 -> i32
      %x4 = arith.trunci %b4 : i32 to i8
      %s2 = arith.xori %s0, %x4 : i8
      %r10 = simulation.ref.subelement %o5[[1]] : !simulation.ref<!array> -> !r8
      %v10 = simulation.ref.load %r10 : !r8 -> i8
      %s3 = arith.xori %s2, %v10 : i8
      %r11 = simulation.ref.subelement %o5[[2]] : !simulation.ref<!array> -> !r8
      %v11 = simulation.ref.load %r11 : !r8 -> i8
      %s4 = arith.xori %s3, %v11 : i8
      %r12 = simulation.ref.subelement %o6[[1, 0]] : !simulation.ref<!record> -> !r8
      %v12 = simulation.ref.load %r12 : !r8 -> i8
      %s5 = arith.xori %s4, %v12 : i8
      %r13 = simulation.ref.subelement %o6[[1, 2]] : !simulation.ref<!record> -> !r8
      %v13 = simulation.ref.load %r13 : !r8 -> i8
      %s6 = arith.xori %s5, %v13 : i8
      %r14 = simulation.ref.subelement %o7[[1, 0]] : !simulation.ref<!matrix> -> !r8
      %v14 = simulation.ref.load %r14 : !r8 -> i8
      %s7 = arith.xori %s6, %v14 : i8
      %r15 = simulation.ref.subelement %o7[[1, 2]] : !simulation.ref<!matrix> -> !r8
      %v15 = simulation.ref.load %r15 : !r8 -> i8
      %s8 = arith.xori %s7, %v15 : i8
      %r16 = simulation.ref.subelement %o8[[0, 0]] : !simulation.ref<!tagged> -> !r8
      %v16 = simulation.ref.load %r16 : !r8 -> i8
      %s9 = arith.xori %s8, %v16 : i8
      %r17 = simulation.ref.subelement %o8[[0, 2]] : !simulation.ref<!tagged> -> !r8
      %v17 = simulation.ref.load %r17 : !r8 -> i8
      %s10 = arith.xori %s9, %v17 : i8
      %m18 = simulation.ref.subelement %o9[[1, 0]] : !simulation.ref<!holder> -> !simulation.ref<i32>
      %r18 = simulation.ref.extract %m18 from 0 : !simulation.ref<i32> -> !r8
      %v18 = simulation.ref.load %r18 : !r8 -> i8
      %s11 = arith.xori %s10, %v18 : i8
      %r19 = simulation.ref.extract %m18 from 16 : !simulation.ref<i32> -> !r8
      %v19 = simulation.ref.load %r19 : !r8 -> i8
      %s12 = arith.xori %s11, %v19 : i8
      simulation.ref.store %s12 to %out : i8, !r8
      simulation.suspend.any %o0, %o1, %o2, %o3, %o4, %o5, %o6, %o7, %o8, %o9 edges [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] to ^b : !rl200, !ri200, !simulation.ref<!words>, !simulation.ref<!fields>, !simulation.ref<!either>, !simulation.ref<!array>, !simulation.ref<!record>, !simulation.ref<!matrix>, !simulation.ref<!tagged>, !simulation.ref<!holder>
    }
    // CHECK-LABEL: simulation.func private @net(
    // CHECK: simulation.ref.store
    // CHECK: %[[PART:.*]] = simulation.net.extract %{{.*}} from 4 {{.*}} -> !simulation.net<!simulation.logic<130>>
    // CHECK-NEXT: simulation.suspend.change %[[PART]] to
    simulation.func private @net(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %a = simulation.context.net %c[0] : !simulation.net<!l200>
      %out = simulation.context.storage %c[12] : !rl4
      cf.br ^b
    ^b:
      %lo = simulation.net.extract %a from 4 : !simulation.net<!l200> -> !simulation.net<!l4>
      %x = simulation.net.read %lo : !simulation.net<!l4> -> !l4
      %hi = simulation.net.extract %a from 130 : !simulation.net<!l200> -> !simulation.net<!l4>
      %y = simulation.net.read %hi : !simulation.net<!l4> -> !l4
      %v = simulation.logic.binary and %x, %y : !l4
      simulation.ref.store %v to %out : !l4, !rl4
      simulation.suspend.change %a to ^b : !simulation.net<!l200>
    }
  }
}
