// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=off}))' | FileCheck %s

// IEEE 1800-2023 10.3.2, 11.5.3. Each assignment reads two parts of an object.
// The wait has a view for each part if the design writes the bits between them
// on their own and never writes both parts at once. Otherwise it has one view.
!l4 = !simulation.logic<4>
!l32 = !simulation.logic<32>
!l200 = !simulation.logic<200>
!words = !simulation.packed_array<0 : 7 x !l32>
!fields = !simulation.packed_struct<[
  #simulation.field<name = "a", type = !l4, ordinal = 0, packedOffset = 8>,
  #simulation.field<name = "b", type = !l4, ordinal = 1, packedOffset = 4>,
  #simulation.field<name = "c", type = !l4, ordinal = 2, packedOffset = 0>]>
!array = !simulation.unpacked_array<0 : 3 x i8>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "a", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i8, ordinal = 1, packedOffset = 0>,
  #simulation.field<name = "c", type = !l4, ordinal = 2, packedOffset = 0>]>
!matrix = !simulation.unpacked_array<0 : 1 x !array>
module {
  simulation.design @apart {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l200 design
    simulation.storage.decl 11 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i200 design
    simulation.storage.decl 12 in 0 : i32 design
    simulation.storage.decl 2 in 0 : !words design
    simulation.storage.decl 13 in 0 : i32 design
    simulation.storage.decl 3 in 0 : !fields design
    simulation.storage.decl 14 in 0 : i32 design
    simulation.storage.decl 4 in 0 : !array design
    simulation.storage.decl 15 in 0 : i32 design
    simulation.storage.decl 5 in 0 : !record design
    simulation.storage.decl 16 in 0 : i32 design
    simulation.storage.decl 6 in 0 : !matrix design
    simulation.storage.decl 17 in 0 : i32 design
    simulation.storage.decl 7 in 0 : i200 design
    simulation.storage.decl 18 in 0 : i32 design
    simulation.storage.decl 8 in 0 : i200 design
    simulation.storage.decl 19 in 0 : i32 design
    simulation.storage.decl 9 in 0 : i200 design
    simulation.storage.decl 20 in 0 : i32 design
    simulation.storage.decl 10 in 0 : i200 design
    simulation.storage.decl 21 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "writer"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "logic"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "bits"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "words"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "fields"
    simulation.code_unit.decl 7 in 0 continuous hierarchy "array"
    simulation.code_unit.decl 8 in 0 continuous hierarchy "record"
    simulation.code_unit.decl 9 in 0 continuous hierarchy "matrix"
    simulation.code_unit.decl 10 in 0 continuous hierarchy "across"
    simulation.code_unit.decl 11 in 0 continuous hierarchy "indexed"
    simulation.code_unit.decl 12 in 0 continuous hierarchy "partly"
    simulation.code_unit.decl 13 in 0 continuous hierarchy "unwritten"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %w = simulation.spawn @writer(%ctx) : !simulation.context -> !simulation.process
      %p0 = simulation.spawn @logic(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @bits(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @words(%ctx) : !simulation.context -> !simulation.process
      %p3 = simulation.spawn @fields(%ctx) : !simulation.context -> !simulation.process
      %p4 = simulation.spawn @array(%ctx) : !simulation.context -> !simulation.process
      %p5 = simulation.spawn @record(%ctx) : !simulation.context -> !simulation.process
      %p6 = simulation.spawn @matrix(%ctx) : !simulation.context -> !simulation.process
      %p7 = simulation.spawn @across(%ctx) : !simulation.context -> !simulation.process
      %p8 = simulation.spawn @indexed(%ctx) : !simulation.context -> !simulation.process
      %p9 = simulation.spawn @partly(%ctx) : !simulation.context -> !simulation.process
      %p10 = simulation.spawn @unwritten(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %where = simulation.context.storage %ctx[11] : !simulation.ref<i32>
      %index = simulation.ref.load %where : !simulation.ref<i32> -> i32
      %o0 = simulation.context.storage %ctx[0] : !simulation.ref<!l200>
      %r0_0 = simulation.ref.extract %o0 from 64 : !simulation.ref<!l200> -> !simulation.ref<!l4>
      %v0_0 = simulation.logic.constant 0 : i4, 0 : i4 : !l4
      simulation.ref.store %v0_0 to %r0_0 : !l4, !simulation.ref<!l4>
      %o1 = simulation.context.storage %ctx[1] : !simulation.ref<i200>
      %r1_0 = simulation.ref.extract %o1 from 64 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1_0 = arith.constant 0 : i4
      simulation.ref.store %v1_0 to %r1_0 : i4, !simulation.ref<i4>
      %o2 = simulation.context.storage %ctx[2] : !simulation.ref<!words>
      %r2_0 = simulation.ref.subelement %o2[[2]] : !simulation.ref<!words> -> !simulation.ref<!l32>
      %v2_0 = simulation.logic.constant 0 : i32, 0 : i32 : !l32
      simulation.ref.store %v2_0 to %r2_0 : !l32, !simulation.ref<!l32>
      %o3 = simulation.context.storage %ctx[3] : !simulation.ref<!fields>
      %r3_0 = simulation.ref.subelement %o3[[1]] : !simulation.ref<!fields> -> !simulation.ref<!l4>
      %v3_0 = simulation.logic.constant 0 : i4, 0 : i4 : !l4
      simulation.ref.store %v3_0 to %r3_0 : !l4, !simulation.ref<!l4>
      %o4 = simulation.context.storage %ctx[4] : !simulation.ref<!array>
      %r4_0 = simulation.ref.subelement %o4[[1]] : !simulation.ref<!array> -> !simulation.ref<i8>
      %v4_0 = arith.constant 0 : i8
      simulation.ref.store %v4_0 to %r4_0 : i8, !simulation.ref<i8>
      %o5 = simulation.context.storage %ctx[5] : !simulation.ref<!record>
      %r5_0 = simulation.ref.subelement %o5[[1]] : !simulation.ref<!record> -> !simulation.ref<i8>
      %v5_0 = arith.constant 0 : i8
      simulation.ref.store %v5_0 to %r5_0 : i8, !simulation.ref<i8>
      %o6 = simulation.context.storage %ctx[6] : !simulation.ref<!matrix>
      %r6_0 = simulation.ref.subelement %o6[[1, 0]] : !simulation.ref<!matrix> -> !simulation.ref<i8>
      %v6_0 = arith.constant 0 : i8
      simulation.ref.store %v6_0 to %r6_0 : i8, !simulation.ref<i8>
      %o7 = simulation.context.storage %ctx[7] : !simulation.ref<i200>
      %r7_0 = simulation.ref.extract %o7 from 64 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v7_0 = arith.constant 0 : i4
      simulation.ref.store %v7_0 to %r7_0 : i4, !simulation.ref<i4>
      %r7_1 = simulation.ref.extract %o7 from 0 : !simulation.ref<i200> -> !simulation.ref<i134>
      %v7_1 = arith.constant 0 : i134
      simulation.ref.store %v7_1 to %r7_1 : i134, !simulation.ref<i134>
      %o8 = simulation.context.storage %ctx[8] : !simulation.ref<i200>
      %r8_0 = simulation.ref.extract %o8 from 64 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v8_0 = arith.constant 0 : i4
      simulation.ref.store %v8_0 to %r8_0 : i4, !simulation.ref<i4>
      %r8_1 = simulation.ref.dyn_extract %o8 from %index : (!simulation.ref<i200>, i32) -> !simulation.ref<i4>
      %v8_1 = arith.constant 0 : i4
      simulation.ref.store %v8_1 to %r8_1 : i4, !simulation.ref<i4>
      %o9 = simulation.context.storage %ctx[9] : !simulation.ref<i200>
      %r9_0 = simulation.ref.extract %o9 from 120 : !simulation.ref<i200> -> !simulation.ref<i20>
      %v9_0 = arith.constant 0 : i20
      simulation.ref.store %v9_0 to %r9_0 : i20, !simulation.ref<i20>
      %o10 = simulation.context.storage %ctx[10] : !simulation.ref<i200>
      %r10_0 = simulation.ref.extract %o10 from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v10_0 = arith.constant 0 : i4
      simulation.ref.store %v10_0 to %r10_0 : i4, !simulation.ref<i4>
      simulation.return
    }

    // A change of the bits between the two parts is a change of neither.
    // CHECK-LABEL: simulation.func private @logic(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[0]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[A:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: %[[C:.*]] = simulation.ref.extract %[[O]] from 130 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: simulation.suspend.any %[[A]], %[[C]] edges [0, 0] to
    simulation.func private @logic(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      %o = simulation.context.storage %ctx[0] : !simulation.ref<!l200>
      %out = simulation.context.storage %ctx[11] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<!l200> -> !simulation.ref<!l4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<!l4> -> !l4
      %b0 = simulation.logic.to_bits %v0 : !l4 -> i4
      %x0 = arith.extui %b0 : i4 to i32
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<!l200> -> !simulation.ref<!l4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<!l4> -> !l4
      %b1 = simulation.logic.to_bits %v1 : !l4 -> i4
      %x1 = arith.extui %b1 : i4 to i32
      %sum = arith.xori %x0, %x1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<!l200>
    }

    // CHECK-LABEL: simulation.func private @bits(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[1]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[A:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<i4>
    // CHECK-NEXT: %[[C:.*]] = simulation.ref.extract %[[O]] from 130 {{.*}} -> !simulation.ref<i4>
    // CHECK-NEXT: simulation.suspend.any %[[A]], %[[C]] edges [0, 0] to
    simulation.func private @bits(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      %o = simulation.context.storage %ctx[1] : !simulation.ref<i200>
      %out = simulation.context.storage %ctx[12] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i4> -> i4
      %x0 = arith.extui %v0 : i4 to i32
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i4> -> i4
      %x1 = arith.extui %v1 : i4 to i32
      %sum = arith.xori %x0, %x1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<i200>
    }

    // CHECK-LABEL: simulation.func private @words(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[2]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[C:.*]] = simulation.ref.extract %[[O]] from 128 {{.*}} -> !simulation.ref<!simulation.logic<32>>
    // CHECK-NEXT: %[[A:.*]] = simulation.ref.extract %[[O]] from 192 {{.*}} -> !simulation.ref<!simulation.logic<32>>
    // CHECK-NEXT: simulation.suspend.any %[[C]], %[[A]] edges [0, 0] to
    simulation.func private @words(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      %o = simulation.context.storage %ctx[2] : !simulation.ref<!words>
      %out = simulation.context.storage %ctx[13] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.subelement %o[[1]] : !simulation.ref<!words> -> !simulation.ref<!l32>
      %v0 = simulation.ref.load %r0 : !simulation.ref<!l32> -> !l32
      %b0 = simulation.logic.to_bits %v0 : !l32 -> i32
      %r1 = simulation.ref.subelement %o[[3]] : !simulation.ref<!words> -> !simulation.ref<!l32>
      %v1 = simulation.ref.load %r1 : !simulation.ref<!l32> -> !l32
      %b1 = simulation.logic.to_bits %v1 : !l32 -> i32
      %sum = arith.xori %b0, %b1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<!words>
    }

    // CHECK-LABEL: simulation.func private @fields(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[3]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[C:.*]] = simulation.ref.extract %[[O]] from 0 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: %[[A:.*]] = simulation.ref.extract %[[O]] from 8 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: simulation.suspend.any %[[C]], %[[A]] edges [0, 0] to
    simulation.func private @fields(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> {
      %o = simulation.context.storage %ctx[3] : !simulation.ref<!fields>
      %out = simulation.context.storage %ctx[14] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.subelement %o[[0]] : !simulation.ref<!fields> -> !simulation.ref<!l4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<!l4> -> !l4
      %b0 = simulation.logic.to_bits %v0 : !l4 -> i4
      %x0 = arith.extui %b0 : i4 to i32
      %r1 = simulation.ref.subelement %o[[2]] : !simulation.ref<!fields> -> !simulation.ref<!l4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<!l4> -> !l4
      %b1 = simulation.logic.to_bits %v1 : !l4 -> i4
      %x1 = arith.extui %b1 : i4 to i32
      %sum = arith.xori %x0, %x1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<!fields>
    }

    // CHECK-LABEL: simulation.func private @array(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[4]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[A:.*]] = simulation.ref.subelement %[[O]]{{\[\[}}0]]
    // CHECK-NEXT: %[[C:.*]] = simulation.ref.subelement %[[O]]{{\[\[}}2]]
    // CHECK-NEXT: simulation.suspend.any %[[A]], %[[C]] edges [0, 0] to
    simulation.func private @array(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 7 : i64}> {
      %o = simulation.context.storage %ctx[4] : !simulation.ref<!array>
      %out = simulation.context.storage %ctx[15] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.subelement %o[[0]] : !simulation.ref<!array> -> !simulation.ref<i8>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i8> -> i8
      %x0 = arith.extui %v0 : i8 to i32
      %r1 = simulation.ref.subelement %o[[2]] : !simulation.ref<!array> -> !simulation.ref<i8>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i8> -> i8
      %x1 = arith.extui %v1 : i8 to i32
      %sum = arith.xori %x0, %x1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<!array>
    }

    // CHECK-LABEL: simulation.func private @record(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[5]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[A:.*]] = simulation.ref.subelement %[[O]]{{\[\[}}0]]
    // CHECK-NEXT: %[[C:.*]] = simulation.ref.subelement %[[O]]{{\[\[}}2]]
    // CHECK-NEXT: simulation.suspend.any %[[A]], %[[C]] edges [0, 0] to
    simulation.func private @record(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 8 : i64}> {
      %o = simulation.context.storage %ctx[5] : !simulation.ref<!record>
      %out = simulation.context.storage %ctx[16] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.subelement %o[[0]] : !simulation.ref<!record> -> !simulation.ref<i8>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i8> -> i8
      %x0 = arith.extui %v0 : i8 to i32
      %r1 = simulation.ref.subelement %o[[2]] : !simulation.ref<!record> -> !simulation.ref<!l4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<!l4> -> !l4
      %b1 = simulation.logic.to_bits %v1 : !l4 -> i4
      %x1 = arith.extui %b1 : i4 to i32
      %sum = arith.xori %x0, %x1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<!record>
    }

    // CHECK-LABEL: simulation.func private @matrix(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[6]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[A:.*]] = simulation.ref.subelement %[[O]]{{\[\[}}0, 3]]
    // CHECK-NEXT: %[[C:.*]] = simulation.ref.subelement %[[O]]{{\[\[}}1, 1]]
    // CHECK-NEXT: simulation.suspend.any %[[A]], %[[C]] edges [0, 0] to
    simulation.func private @matrix(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 9 : i64}> {
      %o = simulation.context.storage %ctx[6] : !simulation.ref<!matrix>
      %out = simulation.context.storage %ctx[17] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.subelement %o[[0, 3]] : !simulation.ref<!matrix> -> !simulation.ref<i8>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i8> -> i8
      %x0 = arith.extui %v0 : i8 to i32
      %r1 = simulation.ref.subelement %o[[1, 1]] : !simulation.ref<!matrix> -> !simulation.ref<i8>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i8> -> i8
      %x1 = arith.extui %v1 : i8 to i32
      %sum = arith.xori %x0, %x1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<!matrix>
    }

    // One write can change both parts, and would then wake two waits.
    // CHECK-LABEL: simulation.func private @across(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[7]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[V:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: simulation.suspend.change %[[V]] to
    simulation.func private @across(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 10 : i64}> {
      %o = simulation.context.storage %ctx[7] : !simulation.ref<i200>
      %out = simulation.context.storage %ctx[18] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i4> -> i4
      %x0 = arith.extui %v0 : i4 to i32
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i4> -> i4
      %x1 = arith.extui %v1 : i4 to i32
      %sum = arith.xori %x0, %x1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<i200>
    }

    // So can a write at an index.
    // CHECK-LABEL: simulation.func private @indexed(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[8]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[V:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: simulation.suspend.change %[[V]] to
    simulation.func private @indexed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 11 : i64}> {
      %o = simulation.context.storage %ctx[8] : !simulation.ref<i200>
      %out = simulation.context.storage %ctx[19] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i4> -> i4
      %x0 = arith.extui %v0 : i4 to i32
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i4> -> i4
      %x1 = arith.extui %v1 : i4 to i32
      %sum = arith.xori %x0, %x1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<i200>
    }

    // Each write changes a part, so nothing is to be gained.
    // CHECK-LABEL: simulation.func private @partly(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[9]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[V:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: simulation.suspend.change %[[V]] to
    simulation.func private @partly(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 12 : i64}> {
      %o = simulation.context.storage %ctx[9] : !simulation.ref<i200>
      %out = simulation.context.storage %ctx[20] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i4> -> i4
      %x0 = arith.extui %v0 : i4 to i32
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i4> -> i4
      %x1 = arith.extui %v1 : i4 to i32
      %sum = arith.xori %x0, %x1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<i200>
    }

    // CHECK-LABEL: simulation.func private @unwritten(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[10]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[V:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: simulation.suspend.change %[[V]] to
    simulation.func private @unwritten(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 13 : i64}> {
      %o = simulation.context.storage %ctx[10] : !simulation.ref<i200>
      %out = simulation.context.storage %ctx[21] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i4> -> i4
      %x0 = arith.extui %v0 : i4 to i32
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i4> -> i4
      %x1 = arith.extui %v1 : i4 to i32
      %sum = arith.xori %x0, %x1 : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.suspend.change %o to ^body : !simulation.ref<i200>
    }
  }
}
