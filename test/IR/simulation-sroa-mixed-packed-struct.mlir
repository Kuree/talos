// RUN: talos-opt %s --sroa --mem2reg | FileCheck %s --check-prefix=SROA
// RUN: talos-opt %s --canonicalize | FileCheck %s --check-prefix=CANON

// IEEE 1800-2023 7.2.1: a packed structure with any four-state member is a
// four-state vector as a whole, so two-state members keep stored X/Z bits
// until read through the member. SROA must not split such structures into
// two-state slots, and canonicalization must not fold away the 4-state to
// 2-state conversion of extracting and re-inserting a two-state member.

!bit = !simulation.logic<1>
!mixed_narrow = !simulation.packed_struct<[
  #simulation.field<name = "b", type = !simulation.logic<1>, ordinal = 0, packedOffset = 1>,
  #simulation.field<name = "c", type = i1, ordinal = 1, packedOffset = 0>
]>
!mixed_medium = !simulation.packed_struct<[
  #simulation.field<name = "a", type = !simulation.logic<64>, ordinal = 0, packedOffset = 32>,
  #simulation.field<name = "c", type = i32, ordinal = 1, packedOffset = 0>
]>
!mixed_wide = !simulation.packed_struct<[
  #simulation.field<name = "a", type = !simulation.logic<128>, ordinal = 0, packedOffset = 2>,
  #simulation.field<name = "b", type = !simulation.logic<1>, ordinal = 1, packedOffset = 1>,
  #simulation.field<name = "c", type = i1, ordinal = 2, packedOffset = 0>
]>
!two_state_arr = !simulation.packed_array<3 : 0 x i1>
!mixed_with_arr = !simulation.packed_struct<[
  #simulation.field<name = "a", type = !simulation.logic<1>, ordinal = 0, packedOffset = 4>,
  #simulation.field<name = "c", type = !two_state_arr, ordinal = 1, packedOffset = 0>
]>
!inner_2s = !simulation.packed_struct<[
  #simulation.field<name = "x", type = i1, ordinal = 0, packedOffset = 1>,
  #simulation.field<name = "y", type = i1, ordinal = 1, packedOffset = 0>
]>
!mixed_with_struct = !simulation.packed_struct<[
  #simulation.field<name = "a", type = !simulation.logic<1>, ordinal = 0, packedOffset = 2>,
  #simulation.field<name = "sub", type = !inner_2s, ordinal = 1, packedOffset = 0>
]>
!inner_2s_union = !simulation.packed_union<fields = [
  #simulation.field<name = "u0", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "u1", type = i8, ordinal = 1, packedOffset = 0>
], isTagged = false>
!mixed_with_union = !simulation.packed_struct<[
  #simulation.field<name = "a", type = !simulation.logic<1>, ordinal = 0, packedOffset = 8>,
  #simulation.field<name = "u", type = !inner_2s_union, ordinal = 1, packedOffset = 0>
]>
!outer_4s_with_mixed = !simulation.packed_struct<[
  #simulation.field<name = "top", type = !simulation.logic<1>, ordinal = 0, packedOffset = 2>,
  #simulation.field<name = "inner", type = !mixed_narrow, ordinal = 1, packedOffset = 0>
]>
!packed_arr_of_mixed = !simulation.packed_array<1 : 0 x !mixed_narrow>
!unpacked_arr_of_mixed = !simulation.unpacked_array<0 : 1 x !mixed_narrow>
!all_4s = !simulation.packed_struct<[
  #simulation.field<name = "a", type = !simulation.logic<1>, ordinal = 0, packedOffset = 1>,
  #simulation.field<name = "b", type = !simulation.logic<1>, ordinal = 1, packedOffset = 0>
]>
!all_2s = !simulation.packed_struct<[
  #simulation.field<name = "a", type = i1, ordinal = 0, packedOffset = 1>,
  #simulation.field<name = "b", type = i1, ordinal = 1, packedOffset = 0>
]>
!unpacked_mixed = !simulation.unpacked_struct<[
  #simulation.field<name = "a", type = !simulation.logic<1>, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "c", type = i1, ordinal = 1, packedOffset = 0>
]>
!packed_union_mixed = !simulation.packed_union<fields = [
  #simulation.field<name = "a", type = !simulation.logic<8>, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i8, ordinal = 1, packedOffset = 0>
], isTagged = false>

module {
  simulation.design @mixed_packed_sroa {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "mixed_narrow"
    simulation.code_unit.decl 2 in 0 function hierarchy "mixed_medium"
    simulation.code_unit.decl 3 in 0 function hierarchy "mixed_wide"
    simulation.code_unit.decl 4 in 0 function hierarchy "mixed_with_arr"
    simulation.code_unit.decl 5 in 0 function hierarchy "mixed_with_struct"
    simulation.code_unit.decl 6 in 0 function hierarchy "mixed_with_union"
    simulation.code_unit.decl 7 in 0 function hierarchy "outer_4s_with_mixed"
    simulation.code_unit.decl 8 in 0 function hierarchy "packed_arr_of_mixed"
    simulation.code_unit.decl 9 in 0 function hierarchy "unpacked_arr_of_mixed"
    simulation.code_unit.decl 10 in 0 function hierarchy "all_4s_splits"
    simulation.code_unit.decl 11 in 0 function hierarchy "all_2s_splits"
    simulation.code_unit.decl 12 in 0 function hierarchy "unpacked_mixed_splits"
    simulation.code_unit.decl 13 in 0 function hierarchy "packed_union_whole"
    simulation.code_unit.decl 14 in 0 function hierarchy "canon_mixed_construct"
    simulation.code_unit.decl 15 in 0 function hierarchy "canon_mixed_insert"
    simulation.code_unit.decl 16 in 0 function hierarchy "canon_all_4s_folds"

    // SROA-LABEL: simulation.func @mixed_narrow(
    // SROA-NOT: simulation.aggregate.extract
    // SROA-NOT: simulation.aggregate.construct
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    simulation.func @mixed_narrow(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<2> {simulation.capture_kind = 2 : i32}, %b: !bit {simulation.capture_kind = 2 : i32}) -> !simulation.logic<2> <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.packed.unflatten %v : (!simulation.logic<2>) -> !mixed_narrow
      %t = simulation.ref.alloc %s : !mixed_narrow -> !simulation.ref<!mixed_narrow>
      %f = simulation.ref.subelement %t[[0]] : !simulation.ref<!mixed_narrow> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f : !bit, !simulation.ref<!bit>
      %w = simulation.ref.load %t : !simulation.ref<!mixed_narrow> -> !mixed_narrow
      %r = simulation.packed.flatten %w : (!mixed_narrow) -> !simulation.logic<2>
      simulation.return %r : !simulation.logic<2>
    }

    // SROA-LABEL: simulation.func @mixed_medium(
    // SROA-NOT: simulation.aggregate.extract
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    simulation.func @mixed_medium(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<96> {simulation.capture_kind = 2 : i32}, %a: !simulation.logic<64> {simulation.capture_kind = 2 : i32}) -> !simulation.logic<96> <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %s = simulation.packed.unflatten %v : (!simulation.logic<96>) -> !mixed_medium
      %t = simulation.ref.alloc %s : !mixed_medium -> !simulation.ref<!mixed_medium>
      %f = simulation.ref.subelement %t[[0]] : !simulation.ref<!mixed_medium> -> !simulation.ref<!simulation.logic<64>>
      simulation.ref.store %a to %f : !simulation.logic<64>, !simulation.ref<!simulation.logic<64>>
      %w = simulation.ref.load %t : !simulation.ref<!mixed_medium> -> !mixed_medium
      %r = simulation.packed.flatten %w : (!mixed_medium) -> !simulation.logic<96>
      simulation.return %r : !simulation.logic<96>
    }

    // SROA-LABEL: simulation.func @mixed_wide(
    // SROA-NOT: simulation.aggregate.extract
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    simulation.func @mixed_wide(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<130> {simulation.capture_kind = 2 : i32}, %b: !bit {simulation.capture_kind = 2 : i32}) -> !simulation.logic<130> <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %s = simulation.packed.unflatten %v : (!simulation.logic<130>) -> !mixed_wide
      %t = simulation.ref.alloc %s : !mixed_wide -> !simulation.ref<!mixed_wide>
      %f = simulation.ref.subelement %t[[1]] : !simulation.ref<!mixed_wide> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f : !bit, !simulation.ref<!bit>
      %w = simulation.ref.load %t : !simulation.ref<!mixed_wide> -> !mixed_wide
      %r = simulation.packed.flatten %w : (!mixed_wide) -> !simulation.logic<130>
      simulation.return %r : !simulation.logic<130>
    }

    // SROA-LABEL: simulation.func @mixed_with_arr(
    // SROA-NOT: simulation.aggregate.extract
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    simulation.func @mixed_with_arr(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<5> {simulation.capture_kind = 2 : i32}, %a: !bit {simulation.capture_kind = 2 : i32}) -> !simulation.logic<5> <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %s = simulation.packed.unflatten %v : (!simulation.logic<5>) -> !mixed_with_arr
      %t = simulation.ref.alloc %s : !mixed_with_arr -> !simulation.ref<!mixed_with_arr>
      %f = simulation.ref.subelement %t[[0]] : !simulation.ref<!mixed_with_arr> -> !simulation.ref<!bit>
      simulation.ref.store %a to %f : !bit, !simulation.ref<!bit>
      %w = simulation.ref.load %t : !simulation.ref<!mixed_with_arr> -> !mixed_with_arr
      %r = simulation.packed.flatten %w : (!mixed_with_arr) -> !simulation.logic<5>
      simulation.return %r : !simulation.logic<5>
    }

    // SROA-LABEL: simulation.func @mixed_with_struct(
    // SROA-NOT: simulation.aggregate.extract
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    simulation.func @mixed_with_struct(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<3> {simulation.capture_kind = 2 : i32}, %a: !bit {simulation.capture_kind = 2 : i32}) -> !simulation.logic<3> <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %s = simulation.packed.unflatten %v : (!simulation.logic<3>) -> !mixed_with_struct
      %t = simulation.ref.alloc %s : !mixed_with_struct -> !simulation.ref<!mixed_with_struct>
      %f = simulation.ref.subelement %t[[0]] : !simulation.ref<!mixed_with_struct> -> !simulation.ref<!bit>
      simulation.ref.store %a to %f : !bit, !simulation.ref<!bit>
      %w = simulation.ref.load %t : !simulation.ref<!mixed_with_struct> -> !mixed_with_struct
      %r = simulation.packed.flatten %w : (!mixed_with_struct) -> !simulation.logic<3>
      simulation.return %r : !simulation.logic<3>
    }

    // SROA-LABEL: simulation.func @mixed_with_union(
    // SROA-NOT: simulation.aggregate.extract
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_struct<
    simulation.func @mixed_with_union(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<9> {simulation.capture_kind = 2 : i32}, %a: !bit {simulation.capture_kind = 2 : i32}) -> !simulation.logic<9> <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %s = simulation.packed.unflatten %v : (!simulation.logic<9>) -> !mixed_with_union
      %t = simulation.ref.alloc %s : !mixed_with_union -> !simulation.ref<!mixed_with_union>
      %f = simulation.ref.subelement %t[[0]] : !simulation.ref<!mixed_with_union> -> !simulation.ref<!bit>
      simulation.ref.store %a to %f : !bit, !simulation.ref<!bit>
      %w = simulation.ref.load %t : !simulation.ref<!mixed_with_union> -> !mixed_with_union
      %r = simulation.packed.flatten %w : (!mixed_with_union) -> !simulation.logic<9>
      simulation.return %r : !simulation.logic<9>
    }

    // Outer 4-state packed struct splits into 4-state fields; inner mixed struct
    // stays intact as a 4-state slot.
    // SROA-LABEL: simulation.func @outer_4s_with_mixed(
    // SROA-NOT: -> i1
    // SROA: simulation.ref.alloc {{.*}} : !simulation.packed_struct<[#simulation.field<name = "b"
    simulation.func @outer_4s_with_mixed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<3> {simulation.capture_kind = 2 : i32}, %b: !bit {simulation.capture_kind = 2 : i32}) -> !simulation.logic<3> <{entry_kind = 8 : i32, code_unit_id = 7 : i64}> {
      %s = simulation.packed.unflatten %v : (!simulation.logic<3>) -> !outer_4s_with_mixed
      %t = simulation.ref.alloc %s : !outer_4s_with_mixed -> !simulation.ref<!outer_4s_with_mixed>
      %f = simulation.ref.subelement %t[[1, 0]] : !simulation.ref<!outer_4s_with_mixed> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f : !bit, !simulation.ref<!bit>
      %w = simulation.ref.load %t : !simulation.ref<!outer_4s_with_mixed> -> !outer_4s_with_mixed
      %r = simulation.packed.flatten %w : (!outer_4s_with_mixed) -> !simulation.logic<3>
      simulation.return %r : !simulation.logic<3>
    }

    // Packed array of mixed packed struct splits into 4-state struct slots;
    // the inner mixed struct stays intact.
    // SROA-LABEL: simulation.func @packed_arr_of_mixed(
    // SROA-NOT: -> i1
    // SROA: simulation.ref.alloc {{.*}} : !simulation.packed_struct<[#simulation.field<name = "b"
    simulation.func @packed_arr_of_mixed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<4> {simulation.capture_kind = 2 : i32}, %b: !bit {simulation.capture_kind = 2 : i32}) -> !simulation.logic<4> <{entry_kind = 8 : i32, code_unit_id = 8 : i64}> {
      %s = simulation.packed.unflatten %v : (!simulation.logic<4>) -> !packed_arr_of_mixed
      %t = simulation.ref.alloc %s : !packed_arr_of_mixed -> !simulation.ref<!packed_arr_of_mixed>
      %f = simulation.ref.subelement %t[[0, 0]] : !simulation.ref<!packed_arr_of_mixed> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f : !bit, !simulation.ref<!bit>
      %w = simulation.ref.load %t : !simulation.ref<!packed_arr_of_mixed> -> !packed_arr_of_mixed
      %r = simulation.packed.flatten %w : (!packed_arr_of_mixed) -> !simulation.logic<4>
      simulation.return %r : !simulation.logic<4>
    }

    // Unpacked array of mixed packed struct splits into 4-state struct slots;
    // the inner mixed struct stays intact.
    // SROA-LABEL: simulation.func @unpacked_arr_of_mixed(
    // SROA-NOT: -> i1
    // SROA: simulation.ref.alloc {{.*}} : !simulation.packed_struct<[#simulation.field<name = "b"
    simulation.func @unpacked_arr_of_mixed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !unpacked_arr_of_mixed {simulation.capture_kind = 2 : i32}, %b: !bit {simulation.capture_kind = 2 : i32}) -> !unpacked_arr_of_mixed <{entry_kind = 8 : i32, code_unit_id = 9 : i64}> {
      %t = simulation.ref.alloc %v : !unpacked_arr_of_mixed -> !simulation.ref<!unpacked_arr_of_mixed>
      %f = simulation.ref.subelement %t[[0, 0]] : !simulation.ref<!unpacked_arr_of_mixed> -> !simulation.ref<!bit>
      simulation.ref.store %b to %f : !bit, !simulation.ref<!bit>
      %w = simulation.ref.load %t : !simulation.ref<!unpacked_arr_of_mixed> -> !unpacked_arr_of_mixed
      simulation.return %w : !unpacked_arr_of_mixed
    }

    // All-4-state packed struct still splits and promotes.
    // SROA-LABEL: simulation.func @all_4s_splits(
    // SROA-NOT: simulation.ref.alloc
    // SROA: simulation.aggregate.construct %arg2,
    simulation.func @all_4s_splits(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<2> {simulation.capture_kind = 2 : i32}, %a: !bit {simulation.capture_kind = 2 : i32}) -> !simulation.logic<2> <{entry_kind = 8 : i32, code_unit_id = 10 : i64}> {
      %s = simulation.packed.unflatten %v : (!simulation.logic<2>) -> !all_4s
      %t = simulation.ref.alloc %s : !all_4s -> !simulation.ref<!all_4s>
      %f = simulation.ref.subelement %t[[0]] : !simulation.ref<!all_4s> -> !simulation.ref<!bit>
      simulation.ref.store %a to %f : !bit, !simulation.ref<!bit>
      %w = simulation.ref.load %t : !simulation.ref<!all_4s> -> !all_4s
      %r = simulation.packed.flatten %w : (!all_4s) -> !simulation.logic<2>
      simulation.return %r : !simulation.logic<2>
    }

    // All-2-state packed struct still splits and promotes.
    // SROA-LABEL: simulation.func @all_2s_splits(
    // SROA-NOT: simulation.ref.alloc
    // SROA: simulation.aggregate.construct %arg2,
    simulation.func @all_2s_splits(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: i2 {simulation.capture_kind = 2 : i32}, %a: i1 {simulation.capture_kind = 2 : i32}) -> i2 <{entry_kind = 8 : i32, code_unit_id = 11 : i64}> {
      %s = simulation.packed.unflatten %v : (i2) -> !all_2s
      %t = simulation.ref.alloc %s : !all_2s -> !simulation.ref<!all_2s>
      %f = simulation.ref.subelement %t[[0]] : !simulation.ref<!all_2s> -> !simulation.ref<i1>
      simulation.ref.store %a to %f : i1, !simulation.ref<i1>
      %w = simulation.ref.load %t : !simulation.ref<!all_2s> -> !all_2s
      %r = simulation.packed.flatten %w : (!all_2s) -> i2
      simulation.return %r : i2
    }

    // Unpacked struct with 2-state and 4-state members still splits (7.2.1).
    // SROA-LABEL: simulation.func @unpacked_mixed_splits(
    // SROA-NOT: simulation.ref.alloc
    // SROA: simulation.aggregate.construct %arg2,
    simulation.func @unpacked_mixed_splits(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !unpacked_mixed {simulation.capture_kind = 2 : i32}, %a: !bit {simulation.capture_kind = 2 : i32}) -> !unpacked_mixed <{entry_kind = 8 : i32, code_unit_id = 12 : i64}> {
      %t = simulation.ref.alloc %v : !unpacked_mixed -> !simulation.ref<!unpacked_mixed>
      %f = simulation.ref.subelement %t[[0]] : !simulation.ref<!unpacked_mixed> -> !simulation.ref<!bit>
      simulation.ref.store %a to %f : !bit, !simulation.ref<!bit>
      %w = simulation.ref.load %t : !simulation.ref<!unpacked_mixed> -> !unpacked_mixed
      simulation.return %w : !unpacked_mixed
    }

    // Mixed packed union read as a whole is not split (7.3.1).
    // SROA-LABEL: simulation.func @packed_union_whole(
    // SROA: simulation.ref.alloc {{.*}} -> !simulation.ref<!simulation.packed_union<
    simulation.func @packed_union_whole(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<8> {simulation.capture_kind = 2 : i32}) -> !simulation.logic<8> <{entry_kind = 8 : i32, code_unit_id = 13 : i64}> {
      %u = simulation.packed.unflatten %v : (!simulation.logic<8>) -> !packed_union_mixed
      %t = simulation.ref.alloc %u : !packed_union_mixed -> !simulation.ref<!packed_union_mixed>
      %f = simulation.ref.subelement %t[[1]] : !simulation.ref<!packed_union_mixed> -> !simulation.ref<i8>
      %b = simulation.ref.load %f : !simulation.ref<i8> -> i8
      %w = simulation.ref.load %t : !simulation.ref<!packed_union_mixed> -> !packed_union_mixed
      %r = simulation.packed.flatten %w : (!packed_union_mixed) -> !simulation.logic<8>
      simulation.return %r : !simulation.logic<8>
    }

    // Canonicalizer must preserve 4-state->2-state conversion on reconstruct
    // from member extracts of a mixed packed struct.
    // CANON-LABEL: simulation.func @canon_mixed_construct(
    // CANON: simulation.aggregate.extract %arg1[0]
    // CANON: simulation.aggregate.extract %arg1[1]
    // CANON: simulation.aggregate.construct
    simulation.func @canon_mixed_construct(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %s: !mixed_narrow {simulation.capture_kind = 2 : i32}) -> !mixed_narrow <{entry_kind = 8 : i32, code_unit_id = 14 : i64}> {
      %e0 = simulation.aggregate.extract %s[0] : (!mixed_narrow) -> !bit
      %e1 = simulation.aggregate.extract %s[1] : (!mixed_narrow) -> i1
      %rebuilt = simulation.aggregate.construct %e0, %e1 : (!bit, i1) -> !mixed_narrow
      simulation.return %rebuilt : !mixed_narrow
    }

    // Canonicalizer must preserve 4-state->2-state conversion on self-insert
    // of a 2-state member in a mixed packed struct.
    // CANON-LABEL: simulation.func @canon_mixed_insert(
    // CANON: simulation.aggregate.extract %arg1[1]
    // CANON: simulation.aggregate.insert
    simulation.func @canon_mixed_insert(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %s: !mixed_narrow {simulation.capture_kind = 2 : i32}) -> !mixed_narrow <{entry_kind = 8 : i32, code_unit_id = 15 : i64}> {
      %e1 = simulation.aggregate.extract %s[1] : (!mixed_narrow) -> i1
      %rebuilt = simulation.aggregate.insert %e1 into %s[1] : (!mixed_narrow, i1) -> !mixed_narrow
      simulation.return %rebuilt : !mixed_narrow
    }

    // All-4-state packed struct extract+construct/insert still folds to identity.
    // CANON-LABEL: simulation.func @canon_all_4s_folds(
    // CANON-NOT: simulation.aggregate.extract
    // CANON-NOT: simulation.aggregate.construct
    // CANON-NOT: simulation.aggregate.insert
    // CANON: simulation.return %arg1
    simulation.func @canon_all_4s_folds(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %s: !all_4s {simulation.capture_kind = 2 : i32}) -> !all_4s <{entry_kind = 8 : i32, code_unit_id = 16 : i64}> {
      %e0 = simulation.aggregate.extract %s[0] : (!all_4s) -> !bit
      %e1 = simulation.aggregate.extract %s[1] : (!all_4s) -> !bit
      %c = simulation.aggregate.construct %e0, %e1 : (!bit, !bit) -> !all_4s
      %e2 = simulation.aggregate.extract %c[1] : (!all_4s) -> !bit
      %i = simulation.aggregate.insert %e2 into %c[1] : (!all_4s, !bit) -> !all_4s
      simulation.return %i : !all_4s
    }
  }
}
