// RUN: talos-opt %s --sroa --mem2reg | FileCheck %s --check-prefix=SROA
// RUN: talos-opt %s --canonicalize | FileCheck %s --check-prefix=CANON

// IEEE 1800-2023 7.2.1, 7.3.1: a packed struct with any 4-state member is a
// 4-state vector as a whole, so 2-state members keep stored X/Z bits until
// read through the member. SROA must not split mixed packed structs (or whole-
// read mixed packed unions), and canonicalize must keep extract+construct/insert
// on mixed packed structs while folding pure 4-state ones.

!bit = !simulation.logic<1>
!mn = !simulation.packed_struct<[#simulation.field<name = "b", type = !bit, ordinal = 0, packedOffset = 1>, #simulation.field<name = "c", type = i1, ordinal = 1, packedOffset = 0>]>
!mm = !simulation.packed_struct<[#simulation.field<name = "a", type = !simulation.logic<64>, ordinal = 0, packedOffset = 32>, #simulation.field<name = "c", type = i32, ordinal = 1, packedOffset = 0>]>
!mw = !simulation.packed_struct<[#simulation.field<name = "a", type = !simulation.logic<128>, ordinal = 0, packedOffset = 2>, #simulation.field<name = "b", type = !bit, ordinal = 1, packedOffset = 1>, #simulation.field<name = "c", type = i1, ordinal = 2, packedOffset = 0>]>
!arr2 = !simulation.packed_array<3 : 0 x i1>
!ma = !simulation.packed_struct<[#simulation.field<name = "a", type = !bit, ordinal = 0, packedOffset = 4>, #simulation.field<name = "c", type = !arr2, ordinal = 1, packedOffset = 0>]>
!in2s = !simulation.packed_struct<[#simulation.field<name = "x", type = i1, ordinal = 0, packedOffset = 1>, #simulation.field<name = "y", type = i1, ordinal = 1, packedOffset = 0>]>
!ms = !simulation.packed_struct<[#simulation.field<name = "a", type = !bit, ordinal = 0, packedOffset = 2>, #simulation.field<name = "sub", type = !in2s, ordinal = 1, packedOffset = 0>]>
!in2u = !simulation.packed_union<fields = [#simulation.field<name = "u0", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "u1", type = i8, ordinal = 1, packedOffset = 0>], isTagged = false>
!mu = !simulation.packed_struct<[#simulation.field<name = "a", type = !bit, ordinal = 0, packedOffset = 8>, #simulation.field<name = "u", type = !in2u, ordinal = 1, packedOffset = 0>]>
!outer = !simulation.packed_struct<[#simulation.field<name = "top", type = !bit, ordinal = 0, packedOffset = 2>, #simulation.field<name = "inner", type = !mn, ordinal = 1, packedOffset = 0>]>
!pam = !simulation.packed_array<1 : 0 x !mn>
!uam = !simulation.unpacked_array<0 : 1 x !mn>
!a4 = !simulation.packed_struct<[#simulation.field<name = "a", type = !bit, ordinal = 0, packedOffset = 1>, #simulation.field<name = "b", type = !bit, ordinal = 1, packedOffset = 0>]>
!a2 = !simulation.packed_struct<[#simulation.field<name = "a", type = i1, ordinal = 0, packedOffset = 1>, #simulation.field<name = "b", type = i1, ordinal = 1, packedOffset = 0>]>
!um = !simulation.unpacked_struct<[#simulation.field<name = "a", type = !bit, ordinal = 0, packedOffset = 0>, #simulation.field<name = "c", type = i1, ordinal = 1, packedOffset = 0>]>
!pum = !simulation.packed_union<fields = [#simulation.field<name = "a", type = !simulation.logic<8>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i8, ordinal = 1, packedOffset = 0>], isTagged = false>

module {
  simulation.design @mixed_packed_sroa {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "k"
    simulation.code_unit.decl 2 in 0 function hierarchy "o"
    simulation.code_unit.decl 3 in 0 function hierarchy "s"
    simulation.code_unit.decl 4 in 0 function hierarchy "m"
    simulation.code_unit.decl 5 in 0 function hierarchy "f"

    // Mixed packed structs (2b, 96b, 130b, with 2-state array/struct/union) and
    // whole-read mixed packed union stay unsplit.
    // SROA-LABEL: simulation.func @keep_mixed(
    // SROA-NOT: simulation.aggregate.extract
    // SROA-NOT: simulation.aggregate.construct
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_union<
    simulation.func @keep_mixed(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !bit {simulation.capture_kind = 2 : i32}, %a64: !simulation.logic<64> {simulation.capture_kind = 2 : i32}, %v2: !simulation.logic<2> {simulation.capture_kind = 2 : i32}, %v96: !simulation.logic<96> {simulation.capture_kind = 2 : i32}, %v130: !simulation.logic<130> {simulation.capture_kind = 2 : i32}, %v5: !simulation.logic<5> {simulation.capture_kind = 2 : i32}, %v3: !simulation.logic<3> {simulation.capture_kind = 2 : i32}, %v9: !simulation.logic<9> {simulation.capture_kind = 2 : i32}, %v8: !simulation.logic<8> {simulation.capture_kind = 2 : i32}) -> (!simulation.logic<2>, !simulation.logic<96>, !simulation.logic<130>, !simulation.logic<5>, !simulation.logic<3>, !simulation.logic<9>, !simulation.logic<8>) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s0 = simulation.packed.unflatten %v2 : (!simulation.logic<2>) -> !mn
      %t0 = simulation.ref.alloc %s0 : !mn -> !simulation.ref<!mn>
      %f0 = simulation.ref.subelement %t0[[0]] : !simulation.ref<!mn> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f0 : !bit, !simulation.ref<!bit>
      %w0 = simulation.ref.load %t0 : !simulation.ref<!mn> -> !mn
      %r0 = simulation.packed.flatten %w0 : (!mn) -> !simulation.logic<2>

      %s1 = simulation.packed.unflatten %v96 : (!simulation.logic<96>) -> !mm
      %t1 = simulation.ref.alloc %s1 : !mm -> !simulation.ref<!mm>
      %f1 = simulation.ref.subelement %t1[[0]] : !simulation.ref<!mm> -> !simulation.ref<!simulation.logic<64>>
      simulation.ref.store %a64 to %f1 : !simulation.logic<64>, !simulation.ref<!simulation.logic<64>>
      %w1 = simulation.ref.load %t1 : !simulation.ref<!mm> -> !mm
      %r1 = simulation.packed.flatten %w1 : (!mm) -> !simulation.logic<96>

      %s2 = simulation.packed.unflatten %v130 : (!simulation.logic<130>) -> !mw
      %t2 = simulation.ref.alloc %s2 : !mw -> !simulation.ref<!mw>
      %f2 = simulation.ref.subelement %t2[[1]] : !simulation.ref<!mw> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f2 : !bit, !simulation.ref<!bit>
      %w2 = simulation.ref.load %t2 : !simulation.ref<!mw> -> !mw
      %r2 = simulation.packed.flatten %w2 : (!mw) -> !simulation.logic<130>

      %s3 = simulation.packed.unflatten %v5 : (!simulation.logic<5>) -> !ma
      %t3 = simulation.ref.alloc %s3 : !ma -> !simulation.ref<!ma>
      %f3 = simulation.ref.subelement %t3[[0]] : !simulation.ref<!ma> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f3 : !bit, !simulation.ref<!bit>
      %w3 = simulation.ref.load %t3 : !simulation.ref<!ma> -> !ma
      %r3 = simulation.packed.flatten %w3 : (!ma) -> !simulation.logic<5>

      %s4 = simulation.packed.unflatten %v3 : (!simulation.logic<3>) -> !ms
      %t4 = simulation.ref.alloc %s4 : !ms -> !simulation.ref<!ms>
      %f4 = simulation.ref.subelement %t4[[0]] : !simulation.ref<!ms> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f4 : !bit, !simulation.ref<!bit>
      %w4 = simulation.ref.load %t4 : !simulation.ref<!ms> -> !ms
      %r4 = simulation.packed.flatten %w4 : (!ms) -> !simulation.logic<3>

      %s5 = simulation.packed.unflatten %v9 : (!simulation.logic<9>) -> !mu
      %t5 = simulation.ref.alloc %s5 : !mu -> !simulation.ref<!mu>
      %f5 = simulation.ref.subelement %t5[[0]] : !simulation.ref<!mu> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f5 : !bit, !simulation.ref<!bit>
      %w5 = simulation.ref.load %t5 : !simulation.ref<!mu> -> !mu
      %r5 = simulation.packed.flatten %w5 : (!mu) -> !simulation.logic<9>

      %u = simulation.packed.unflatten %v8 : (!simulation.logic<8>) -> !pum
      %tu = simulation.ref.alloc %u : !pum -> !simulation.ref<!pum>
      %fu = simulation.ref.subelement %tu[[1]] : !simulation.ref<!pum> -> !simulation.ref<i8>
      %bu = simulation.ref.load %fu : !simulation.ref<i8> -> i8
      %wu = simulation.ref.load %tu : !simulation.ref<!pum> -> !pum
      %ru = simulation.packed.flatten %wu : (!pum) -> !simulation.logic<8>
      simulation.return %r0, %r1, %r2, %r3, %r4, %r5, %ru : !simulation.logic<2>, !simulation.logic<96>, !simulation.logic<130>, !simulation.logic<5>, !simulation.logic<3>, !simulation.logic<9>, !simulation.logic<8>
    }

    // Outer 4-state struct, packed array, and unpacked array split into inner mixed struct slots, which stay intact.
    // SROA-LABEL: simulation.func @split_outer(
    // SROA-NOT: -> i1
    // SROA: simulation.ref.alloc {{.*}} : !simulation.packed_struct<[#simulation.field<name = "b"
    // SROA: simulation.ref.alloc {{.*}} : !simulation.packed_struct<[#simulation.field<name = "b"
    // SROA: simulation.ref.alloc {{.*}} : !simulation.packed_struct<[#simulation.field<name = "b"
    simulation.func @split_outer(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !bit {simulation.capture_kind = 2 : i32}, %v3: !simulation.logic<3> {simulation.capture_kind = 2 : i32}, %v4: !simulation.logic<4> {simulation.capture_kind = 2 : i32}, %vu: !uam {simulation.capture_kind = 2 : i32}) -> (!simulation.logic<3>, !simulation.logic<4>, !uam) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %s0 = simulation.packed.unflatten %v3 : (!simulation.logic<3>) -> !outer
      %t0 = simulation.ref.alloc %s0 : !outer -> !simulation.ref<!outer>
      %f0 = simulation.ref.subelement %t0[[1, 0]] : !simulation.ref<!outer> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f0 : !bit, !simulation.ref<!bit>
      %w0 = simulation.ref.load %t0 : !simulation.ref<!outer> -> !outer
      %r0 = simulation.packed.flatten %w0 : (!outer) -> !simulation.logic<3>

      %s1 = simulation.packed.unflatten %v4 : (!simulation.logic<4>) -> !pam
      %t1 = simulation.ref.alloc %s1 : !pam -> !simulation.ref<!pam>
      %f1 = simulation.ref.subelement %t1[[0, 0]] : !simulation.ref<!pam> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f1 : !bit, !simulation.ref<!bit>
      %w1 = simulation.ref.load %t1 : !simulation.ref<!pam> -> !pam
      %r1 = simulation.packed.flatten %w1 : (!pam) -> !simulation.logic<4>

      %t2 = simulation.ref.alloc %vu : !uam -> !simulation.ref<!uam>
      %f2 = simulation.ref.subelement %t2[[0, 0]] : !simulation.ref<!uam> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f2 : !bit, !simulation.ref<!bit>
      %w2 = simulation.ref.load %t2 : !simulation.ref<!uam> -> !uam
      simulation.return %r0, %r1, %w2 : !simulation.logic<3>, !simulation.logic<4>, !uam
    }

    // Negative: all-4-state packed, all-2-state packed, and unpacked mixed structs still split and promote.
    // SROA-LABEL: simulation.func @split_clean(
    // SROA-NOT: simulation.ref.alloc
    // SROA: simulation.aggregate.construct %arg1,
    // SROA: simulation.aggregate.construct %arg2,
    // SROA: simulation.aggregate.construct %arg1,
    simulation.func @split_clean(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %a4v: !bit {simulation.capture_kind = 2 : i32}, %a2v: i1 {simulation.capture_kind = 2 : i32}, %v4: !simulation.logic<2> {simulation.capture_kind = 2 : i32}, %v2: i2 {simulation.capture_kind = 2 : i32}, %vu: !um {simulation.capture_kind = 2 : i32}) -> (!simulation.logic<2>, i2, !um) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %s0 = simulation.packed.unflatten %v4 : (!simulation.logic<2>) -> !a4
      %t0 = simulation.ref.alloc %s0 : !a4 -> !simulation.ref<!a4>
      %f0 = simulation.ref.subelement %t0[[0]] : !simulation.ref<!a4> -> !simulation.ref<!bit>
      simulation.ref.store %a4v to %f0 : !bit, !simulation.ref<!bit>
      %w0 = simulation.ref.load %t0 : !simulation.ref<!a4> -> !a4
      %r0 = simulation.packed.flatten %w0 : (!a4) -> !simulation.logic<2>

      %s1 = simulation.packed.unflatten %v2 : (i2) -> !a2
      %t1 = simulation.ref.alloc %s1 : !a2 -> !simulation.ref<!a2>
      %f1 = simulation.ref.subelement %t1[[0]] : !simulation.ref<!a2> -> !simulation.ref<i1>
      simulation.ref.store %a2v to %f1 : i1, !simulation.ref<i1>
      %w1 = simulation.ref.load %t1 : !simulation.ref<!a2> -> !a2
      %r1 = simulation.packed.flatten %w1 : (!a2) -> i2

      %t2 = simulation.ref.alloc %vu : !um -> !simulation.ref<!um>
      %f2 = simulation.ref.subelement %t2[[0]] : !simulation.ref<!um> -> !simulation.ref<!bit>
      simulation.ref.store %a4v to %f2 : !bit, !simulation.ref<!bit>
      %w2 = simulation.ref.load %t2 : !simulation.ref<!um> -> !um
      simulation.return %r0, %r1, %w2 : !simulation.logic<2>, i2, !um
    }

    // Canonicalizer keeps reconstruct and self-insert on mixed packed struct.
    // CANON-LABEL: simulation.func @canon_mixed(
    // CANON: simulation.aggregate.extract %arg1[0]
    // CANON: simulation.aggregate.extract %arg1[1]
    // CANON: simulation.aggregate.construct
    // CANON: simulation.aggregate.insert
    simulation.func @canon_mixed(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %s: !mn {simulation.capture_kind = 2 : i32}) -> (!mn, !mn) <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %e0 = simulation.aggregate.extract %s[0] : (!mn) -> !bit
      %e1 = simulation.aggregate.extract %s[1] : (!mn) -> i1
      %r0 = simulation.aggregate.construct %e0, %e1 : (!bit, i1) -> !mn
      %r1 = simulation.aggregate.insert %e1 into %s[1] : (!mn, i1) -> !mn
      simulation.return %r0, %r1 : !mn, !mn
    }

    // Negative: all-4-state packed struct extract+construct/insert still folds to identity.
    // CANON-LABEL: simulation.func @canon_all_4s_folds(
    // CANON-NOT: simulation.aggregate.extract
    // CANON-NOT: simulation.aggregate.construct
    // CANON-NOT: simulation.aggregate.insert
    // CANON: simulation.return %arg1
    simulation.func @canon_all_4s_folds(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %s: !a4 {simulation.capture_kind = 2 : i32}) -> !a4 <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %e0 = simulation.aggregate.extract %s[0] : (!a4) -> !bit
      %e1 = simulation.aggregate.extract %s[1] : (!a4) -> !bit
      %k = simulation.aggregate.construct %e0, %e1 : (!bit, !bit) -> !a4
      %e2 = simulation.aggregate.extract %k[1] : (!a4) -> !bit
      %i = simulation.aggregate.insert %e2 into %k[1] : (!a4, !bit) -> !a4
      simulation.return %i : !a4
    }
  }
}
