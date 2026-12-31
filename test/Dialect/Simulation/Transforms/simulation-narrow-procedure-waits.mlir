// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=off}))' | FileCheck %s
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=full}))' | FileCheck %s --check-prefix=FULL

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: each process narrows watches to the longest
// static prefix still read by its body (with vpi=off); vpi=full, single-input,
// dynamic array indexing, packed unions, and constant processes keep theirs.
!c = !simulation.context
!p = !simulation.process
!r8 = !simulation.ref<i8>
!l1 = !simulation.logic<1>
!l4 = !simulation.logic<4>
!l32 = !simulation.logic<32>
!l200 = !simulation.logic<200>
!w32 = !simulation.packed_array<31 : 0 x !l1>
!words = !simulation.packed_array<0 : 7 x !w32>
!fields = !simulation.packed_struct<[#simulation.field<name = "head", type = !l32, ordinal = 0, packedOffset = 4>, #simulation.field<name = "tail", type = !l4, ordinal = 1, packedOffset = 0>]>
!array = !simulation.unpacked_array<0 : 3 x i8>
!record = !simulation.unpacked_struct<[#simulation.field<name = "small", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "wide", type = i64, ordinal = 1, packedOffset = 0>, #simulation.field<name = "last", type = i8, ordinal = 2, packedOffset = 0>]>
!either = !simulation.packed_union<fields = [#simulation.field<name = "whole", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "also", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
module {
  simulation.design @narrow {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : !l200 design
    simulation.storage.decl 3 in 0 : !words design
    simulation.storage.decl 4 in 0 : !fields design
    simulation.storage.decl 5 in 0 : !array design
    simulation.storage.decl 6 in 0 : !record design
    simulation.storage.decl 7 in 0 : i32 design
    simulation.storage.decl 8 in 0 : !either design
    simulation.storage.decl 9 in 0 : !array design
    simulation.storage.decl 10 in 0 : i8 design
    simulation.storage.decl 11 in 0 : i8 design
    simulation.storage.decl 12 in 0 : i8 design
    simulation.storage.decl 13 in 0 : !l4 design
    simulation.storage.decl 14 in 0 : i8 design
    simulation.storage.decl 15 in 0 : i8 design
    simulation.storage.decl 16 in 0 : !l4 design
    simulation.storage.decl 17 in 0 : !w32 design
    simulation.storage.decl 18 in 0 : i8 design
    simulation.storage.decl 19 in 0 : i32 design
    simulation.net.decl 0 in 0 : !l200 design
    simulation.net.decl 1 in 0 : !l1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 6 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 8 in 0 continuous hierarchy "a"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @whole(%c) : !c -> !p
      %p1 = simulation.spawn @single(%c) : !c -> !p
      %p2 = simulation.spawn @aggregates(%c) : !c -> !p
      %p3 = simulation.spawn @part(%c) : !c -> !p
      %p4 = simulation.spawn @net(%c) : !c -> !p
      %p5 = simulation.spawn @constant(%c) : !c -> !p
      %p6 = simulation.spawn @assign(%c) : !c -> !p
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @whole(
    // CHECK: %[[A:.*]] = simulation.context.storage %arg0[0]
    // CHECK: simulation.suspend.any %[[A]] edges [0] to
    // FULL-LABEL: simulation.func private @whole(
    // FULL: simulation.suspend.any %{{.*}}, %{{.*}} edges [0, 0] to
    simulation.func private @whole(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %c[0] : !r8
      %u = simulation.context.storage %c[1] : !r8
      %o = simulation.context.storage %c[10] : !r8
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r8 -> i8
      simulation.ref.store %v to %o : i8, !r8
      simulation.suspend.any %u, %a edges [0, 0] to ^b : !r8, !r8
    }
    // Process that reads all keeps its wait.
    // CHECK-LABEL: simulation.func private @single(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 : !simulation.ref<i8>
    simulation.func private @single(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %a = simulation.context.storage %c[0] : !r8
      %o = simulation.context.storage %c[11] : !r8
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r8 -> i8
      simulation.ref.store %v to %o : i8, !r8
      simulation.suspend.change %a to ^b : !r8
    }
    // Narrowing across slice, packed array element, packed struct field,
    // unpacked element/field; keeping dynamic index, packed union; dropping unused.
    // CHECK-LABEL: simulation.func private @aggregates(
    // CHECK: %[[S2:.*]] = simulation.context.storage %arg0[2]
    // CHECK: %[[S3:.*]] = simulation.context.storage %arg0[3]
    // CHECK: %[[S4:.*]] = simulation.context.storage %arg0[4]
    // CHECK: %[[S5:.*]] = simulation.context.storage %arg0[5]
    // CHECK: %[[S6:.*]] = simulation.context.storage %arg0[6]
    // CHECK: %[[S7:.*]] = simulation.context.storage %arg0[7]
    // CHECK: %[[S9:.*]] = simulation.context.storage %arg0[9]
    // CHECK: %[[S8:.*]] = simulation.context.storage %arg0[8]
    // CHECK: simulation.ref.store %{{.*}} : i32, !simulation.ref<i32>
    // CHECK: %[[P2:.*]] = simulation.ref.extract %[[S2]] from 130 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: %[[P3:.*]] = simulation.ref.extract %[[S3]] from 160 {{.*}} -> !simulation.ref<!simulation.logic<32>>
    // CHECK-NEXT: %[[P4:.*]] = simulation.ref.extract %[[S4]] from 0 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: %[[P5:.*]] = simulation.ref.subelement %[[S5]]{{\[\[}}3]]
    // CHECK-NEXT: %[[P6:.*]] = simulation.ref.subelement %[[S6]]{{\[\[}}2]]
    // CHECK-NEXT: simulation.suspend.any %[[P2]], %[[P3]], %[[P4]], %[[P5]], %[[P6]], %[[S7]], %[[S9]], %[[S8]] edges [0, 0, 0, 0, 0, 0, 0, 0] to
    simulation.func private @aggregates(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %s2 = simulation.context.storage %c[2] : !simulation.ref<!l200>
      %s3 = simulation.context.storage %c[3] : !simulation.ref<!words>
      %s4 = simulation.context.storage %c[4] : !simulation.ref<!fields>
      %s5 = simulation.context.storage %c[5] : !simulation.ref<!array>
      %s6 = simulation.context.storage %c[6] : !simulation.ref<!record>
      %s7 = simulation.context.storage %c[7] : !simulation.ref<i32>
      %s9 = simulation.context.storage %c[9] : !simulation.ref<!array>
      %s8 = simulation.context.storage %c[8] : !simulation.ref<!either>
      %u = simulation.context.storage %c[1] : !r8
      %o4 = simulation.context.storage %c[16] : !simulation.ref<!l4>
      %o32 = simulation.context.storage %c[17] : !simulation.ref<!w32>
      %o8 = simulation.context.storage %c[18] : !r8
      %oi = simulation.context.storage %c[19] : !simulation.ref<i32>
      cf.br ^b
    ^b:
      %p2 = simulation.ref.extract %s2 from 130 : !simulation.ref<!l200> -> !simulation.ref<!l4>
      %v2 = simulation.ref.load %p2 : !simulation.ref<!l4> -> !l4
      %p4 = simulation.ref.subelement %s4[[1]] : !simulation.ref<!fields> -> !simulation.ref<!l4>
      %v4 = simulation.ref.load %p4 : !simulation.ref<!l4> -> !l4
      %m4 = simulation.logic.binary and %v2, %v4 : !l4
      simulation.ref.store %m4 to %o4 : !l4, !simulation.ref<!l4>
      %p3 = simulation.ref.subelement %s3[[2]] : !simulation.ref<!words> -> !simulation.ref<!w32>
      %v3 = simulation.ref.load %p3 : !simulation.ref<!w32> -> !w32
      simulation.ref.store %v3 to %o32 : !w32, !simulation.ref<!w32>
      %p5 = simulation.ref.subelement %s5[[3]] : !simulation.ref<!array> -> !r8
      %v5 = simulation.ref.load %p5 : !r8 -> i8
      %p6 = simulation.ref.subelement %s6[[2]] : !simulation.ref<!record> -> !r8
      %v6 = simulation.ref.load %p6 : !r8 -> i8
      %idx = simulation.ref.load %s7 : !simulation.ref<i32> -> i32
      %p9 = simulation.ref.array_element %s9[%idx] : (!simulation.ref<!array>, i32) -> !r8
      %v9 = simulation.ref.load %p9 : !r8 -> i8
      %x0 = arith.xori %v5, %v6 : i8
      %x1 = arith.xori %x0, %v9 : i8
      simulation.ref.store %x1 to %o8 : i8, !r8
      %p8 = simulation.ref.subelement %s8[[1]] : !simulation.ref<!either> -> !simulation.ref<i32>
      %v8 = simulation.ref.load %p8 : !simulation.ref<i32> -> i32
      simulation.ref.store %v8 to %oi : i32, !simulation.ref<i32>
      simulation.suspend.any %s2, %s3, %s4, %s5, %s6, %s7, %s9, %s8, %u edges [0, 0, 0, 0, 0, 0, 0, 0, 0] to ^b : !simulation.ref<!l200>, !simulation.ref<!words>, !simulation.ref<!fields>, !simulation.ref<!array>, !simulation.ref<!record>, !simulation.ref<i32>, !simulation.ref<!array>, !simulation.ref<!either>, !r8
    }
    // Two-state narrowing of a suspend.change that already watches a part.
    // CHECK-LABEL: simulation.func private @part(
    // CHECK: %[[A:.*]] = simulation.context.storage %arg0[7]
    // CHECK: %[[HALF:.*]] = simulation.ref.extract %[[A]] from 16
    // CHECK: %[[BYTE:.*]] = simulation.ref.extract %[[HALF]] from 8 {{.*}} -> !simulation.ref<i8>
    // CHECK-NEXT: simulation.suspend.change %[[BYTE]] to
    simulation.func private @part(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %a = simulation.context.storage %c[7] : !simulation.ref<i32>
      %h = simulation.ref.extract %a from 16 : !simulation.ref<i32> -> !simulation.ref<i16>
      %o = simulation.context.storage %c[12] : !r8
      cf.br ^b
    ^b:
      %by = simulation.ref.extract %a from 24 : !simulation.ref<i32> -> !r8
      %v = simulation.ref.load %by : !r8 -> i8
      simulation.ref.store %v to %o : i8, !r8
      simulation.suspend.change %h to ^b : !simulation.ref<i16>
    }
    // CHECK-LABEL: simulation.func private @net(
    // CHECK: simulation.ref.store
    // CHECK: %[[PART:.*]] = simulation.net.extract %{{.*}} from 196 {{.*}} -> !simulation.net<!simulation.logic<4>>
    // CHECK-NEXT: simulation.suspend.any %[[PART]] edges [0] to
    simulation.func private @net(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 6 : i64}> {
      %a = simulation.context.net %c[0] : !simulation.net<!l200>
      %u = simulation.context.net %c[1] : !simulation.net<!l1>
      %o = simulation.context.storage %c[13] : !simulation.ref<!l4>
      cf.br ^b
    ^b:
      %pt = simulation.net.extract %a from 196 : !simulation.net<!l200> -> !simulation.net<!l4>
      %v = simulation.net.read %pt : !simulation.net<!l4> -> !l4
      simulation.ref.store %v to %o : !l4, !simulation.ref<!l4>
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !simulation.net<!l200>, !simulation.net<!l1>
    }
    // Constant process must keep its wait so it does not terminate.
    // CHECK-LABEL: simulation.func private @constant(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 : !simulation.ref<i8>
    simulation.func private @constant(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      %u = simulation.context.storage %c[1] : !r8
      %o = simulation.context.storage %c[14] : !r8
      %v = arith.constant 1 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %v to %o : i8, !r8
      simulation.suspend.change %u to ^b : !r8
    }
    // Branching continuous assignment narrows like always_comb.
    // CHECK-LABEL: simulation.func private @assign(
    // CHECK: %[[A:.*]] = simulation.context.storage %arg0[0]
    // CHECK: simulation.suspend.any %[[A]] edges [0] to
    simulation.func private @assign(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 8 : i64}> {
      %a = simulation.context.storage %c[0] : !r8
      %u = simulation.context.storage %c[1] : !r8
      %o = simulation.context.storage %c[15] : !r8
      %z = arith.constant 0 : i8
      %k = arith.constant 1 : i8
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r8 -> i8
      %eq = arith.cmpi eq, %v, %z : i8
      cf.cond_br %eq, ^st(%k : i8), ^st(%v : i8)
    ^st(%nx: i8):
      simulation.ref.store %nx to %o : i8, !r8
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r8, !r8
    }
  }
}
