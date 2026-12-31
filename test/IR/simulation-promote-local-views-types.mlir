// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(canonicalize)))' | FileCheck %s

!ctx = !simulation.context
!uarr2 = !simulation.unpacked_array<0 : 1 x i16>
!uarr4 = !simulation.unpacked_array<0 : 1 x !simulation.logic<16>>
!uarr_wide = !simulation.unpacked_array<0 : 1 x i64>
!uarr_wide4 = !simulation.unpacked_array<0 : 1 x !simulation.logic<72>>
!parr2 = !simulation.packed_array<1 : 0 x i16>
!parr4 = !simulation.packed_array<1 : 0 x !simulation.logic<16>>
!pstruct2 = !simulation.packed_struct<[#simulation.field<name = "a", type = i16, ordinal = 0, packedOffset = 16>, #simulation.field<name = "b", type = i16, ordinal = 1, packedOffset = 0>]>
!pstruct4 = !simulation.packed_struct<[#simulation.field<name = "a", type = !simulation.logic<16>, ordinal = 0, packedOffset = 16>, #simulation.field<name = "b", type = !simulation.logic<16>, ordinal = 1, packedOffset = 0>]>
!punion2 = !simulation.packed_union<fields = [#simulation.field<name = "a", type = i16, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i16, ordinal = 1, packedOffset = 0>], isTagged = false>
!ustruct_small = !simulation.unpacked_struct<[#simulation.field<name = "a", type = i16, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !simulation.logic<16>, ordinal = 1, packedOffset = 0>]>
!uunion = !simulation.unpacked_union<fields = [#simulation.field<name = "a", type = i16, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i16, ordinal = 1, packedOffset = 0>], isTagged = false>
!uunion_tagged = !simulation.unpacked_union<fields = [#simulation.field<name = "a", type = i16, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i16, ordinal = 1, packedOffset = 0>], isTagged = true>
!ustruct_wide = !simulation.unpacked_struct<[
  #simulation.field<name = "v0", type = i64, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "v1", type = !simulation.logic<72>, ordinal = 1, packedOffset = 0>,
  #simulation.field<name = "v2", type = i144, ordinal = 2, packedOffset = 0>,
  #simulation.field<name = "v3", type = f32, ordinal = 3, packedOffset = 0>,
  #simulation.field<name = "v4", type = f64, ordinal = 4, packedOffset = 0>,
  #simulation.field<name = "v5", type = !parr2, ordinal = 5, packedOffset = 0>,
  #simulation.field<name = "v6", type = !pstruct4, ordinal = 6, packedOffset = 0>,
  #simulation.field<name = "v7", type = !punion2, ordinal = 7, packedOffset = 0>,
  #simulation.field<name = "v8", type = !uarr2, ordinal = 8, packedOffset = 0>,
  #simulation.field<name = "v9", type = !ustruct_small, ordinal = 9, packedOffset = 0>,
  #simulation.field<name = "v10", type = !uunion, ordinal = 10, packedOffset = 0>
]>

module {
  simulation.design @promote_local_views_types {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "f1"
    simulation.code_unit.decl 2 in 0 function hierarchy "f2"
    simulation.code_unit.decl 3 in 0 function hierarchy "f3"
    simulation.code_unit.decl 4 in 0 function hierarchy "f4"
    simulation.code_unit.decl 5 in 0 function hierarchy "f5"
    simulation.code_unit.decl 6 in 0 function hierarchy "f6"
    simulation.code_unit.decl 7 in 0 function hierarchy "f7"
    simulation.code_unit.decl 8 in 0 function hierarchy "f8"
    simulation.code_unit.decl 9 in 0 function hierarchy "f9"
    simulation.code_unit.decl 10 in 0 function hierarchy "f10"
    simulation.code_unit.decl 11 in 0 function hierarchy "f11"
    simulation.code_unit.decl 12 in 0 function hierarchy "f12"

    // Small 2-state unpacked array (<=64 bits) promotes subelement views.
    // CHECK-LABEL: simulation.func @small_uarr2
    // CHECK-NOT: simulation.ref.subelement
    // CHECK: simulation.aggregate.insert
    // CHECK: simulation.aggregate.extract
    simulation.func @small_uarr2(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                 %v: i16 {simulation.capture_kind = 2 : i32}) -> i16
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %init = simulation.aggregate.default : !uarr2
      %a = simulation.ref.alloc %init : !uarr2 -> !simulation.ref<!uarr2>
      %e = simulation.ref.subelement %a[[1]] : !simulation.ref<!uarr2> -> !simulation.ref<i16>
      simulation.ref.store %v to %e : i16, !simulation.ref<i16>
      %r = simulation.ref.load %e : !simulation.ref<i16> -> i16
      simulation.return %r : i16
    }

    // Small 4-state unpacked array (<=64 bits) promotes subelement views.
    // CHECK-LABEL: simulation.func @small_uarr4
    // CHECK-NOT: simulation.ref.subelement
    // CHECK: simulation.aggregate.insert
    // CHECK: simulation.aggregate.extract
    simulation.func @small_uarr4(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                 %v: !simulation.logic<16> {simulation.capture_kind = 2 : i32}) -> !simulation.logic<16>
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %init = simulation.aggregate.default : !uarr4
      %a = simulation.ref.alloc %init : !uarr4 -> !simulation.ref<!uarr4>
      %e = simulation.ref.subelement %a[[0]] : !simulation.ref<!uarr4> -> !simulation.ref<!simulation.logic<16>>
      simulation.ref.store %v to %e : !simulation.logic<16>, !simulation.ref<!simulation.logic<16>>
      %r = simulation.ref.load %e : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.return %r : !simulation.logic<16>
    }

    // Small mixed unpacked struct (<=64 bits) promotes subelement views.
    // CHECK-LABEL: simulation.func @small_ustruct
    // CHECK-NOT: simulation.ref.subelement
    // CHECK: simulation.aggregate.insert
    // CHECK: simulation.aggregate.extract
    simulation.func @small_ustruct(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                   %v: i16 {simulation.capture_kind = 2 : i32}) -> i16
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %init = simulation.aggregate.default : !ustruct_small
      %a = simulation.ref.alloc %init : !ustruct_small -> !simulation.ref<!ustruct_small>
      %e = simulation.ref.subelement %a[[0]] : !simulation.ref<!ustruct_small> -> !simulation.ref<i16>
      simulation.ref.store %v to %e : i16, !simulation.ref<i16>
      %r = simulation.ref.load %e : !simulation.ref<i16> -> i16
      simulation.return %r : i16
    }

    // Small packed array, struct, and union (2-state & 4-state) promote via
    // PackedLocalSubelement + PromotePackedLocalView.
    // CHECK-LABEL: simulation.func @small_packed_aggregates
    // CHECK-NOT: simulation.ref.subelement
    // CHECK-NOT: simulation.ref.extract
    // CHECK: simulation.return
    simulation.func @small_packed_aggregates(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v2: i16 {simulation.capture_kind = 2 : i32},
        %v4: !simulation.logic<16> {simulation.capture_kind = 2 : i32}) -> i16
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %i0 = simulation.aggregate.default : !parr2
      %a0 = simulation.ref.alloc %i0 : !parr2 -> !simulation.ref<!parr2>
      %e0 = simulation.ref.subelement %a0[[1]] : !simulation.ref<!parr2> -> !simulation.ref<i16>
      simulation.ref.store %v2 to %e0 : i16, !simulation.ref<i16>
      %r0 = simulation.ref.load %e0 : !simulation.ref<i16> -> i16

      %i1 = simulation.aggregate.default : !parr4
      %a1 = simulation.ref.alloc %i1 : !parr4 -> !simulation.ref<!parr4>
      %e1 = simulation.ref.subelement %a1[[0]] : !simulation.ref<!parr4> -> !simulation.ref<!simulation.logic<16>>
      simulation.ref.store %v4 to %e1 : !simulation.logic<16>, !simulation.ref<!simulation.logic<16>>

      %i2 = simulation.aggregate.default : !pstruct2
      %a2 = simulation.ref.alloc %i2 : !pstruct2 -> !simulation.ref<!pstruct2>
      %e2 = simulation.ref.subelement %a2[[1]] : !simulation.ref<!pstruct2> -> !simulation.ref<i16>
      simulation.ref.store %v2 to %e2 : i16, !simulation.ref<i16>

      %i3 = simulation.aggregate.default : !pstruct4
      %a3 = simulation.ref.alloc %i3 : !pstruct4 -> !simulation.ref<!pstruct4>
      %e3 = simulation.ref.subelement %a3[[0]] : !simulation.ref<!pstruct4> -> !simulation.ref<!simulation.logic<16>>
      simulation.ref.store %v4 to %e3 : !simulation.logic<16>, !simulation.ref<!simulation.logic<16>>

      %i4 = simulation.aggregate.default : !punion2
      %a4 = simulation.ref.alloc %i4 : !punion2 -> !simulation.ref<!punion2>
      %e4 = simulation.ref.subelement %a4[[1]] : !simulation.ref<!punion2> -> !simulation.ref<i16>
      simulation.ref.store %v2 to %e4 : i16, !simulation.ref<i16>
      simulation.return %r0 : i16
    }

    // Wide unpacked array (>64 and >128 bits, 2-state and 4-state) keeps
    // subelement views unpromoted.
    // CHECK-LABEL: simulation.func @wide_uarr_kept
    // CHECK: simulation.ref.subelement
    // CHECK: simulation.ref.subelement
    simulation.func @wide_uarr_kept(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v2: i64 {simulation.capture_kind = 2 : i32},
        %v4: !simulation.logic<72> {simulation.capture_kind = 2 : i32}) -> i64
        <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %i0 = simulation.aggregate.default : !uarr_wide
      %a0 = simulation.ref.alloc %i0 : !uarr_wide -> !simulation.ref<!uarr_wide>
      %e0 = simulation.ref.subelement %a0[[0]] : !simulation.ref<!uarr_wide> -> !simulation.ref<i64>
      simulation.ref.store %v2 to %e0 : i64, !simulation.ref<i64>
      %r0 = simulation.ref.load %e0 : !simulation.ref<i64> -> i64

      %i1 = simulation.aggregate.default : !uarr_wide4
      %a1 = simulation.ref.alloc %i1 : !uarr_wide4 -> !simulation.ref<!uarr_wide4>
      %e1 = simulation.ref.subelement %a1[[1]] : !simulation.ref<!uarr_wide4> -> !simulation.ref<!simulation.logic<72>>
      simulation.ref.store %v4 to %e1 : !simulation.logic<72>, !simulation.ref<!simulation.logic<72>>
      simulation.return %r0 : i64
    }

    // Wide heterogeneous unpacked struct keeps subelement views unpromoted.
    // CHECK-LABEL: simulation.func @wide_ustruct_kept
    // CHECK: simulation.ref.subelement %{{.*}}{{\[\[0\]\]}}
    // CHECK: simulation.ref.subelement %{{.*}}{{\[\[2\]\]}}
    // CHECK: simulation.ref.subelement %{{.*}}{{\[\[10\]\]}}
    simulation.func @wide_ustruct_kept(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v0: i64 {simulation.capture_kind = 2 : i32},
        %v2: i144 {simulation.capture_kind = 2 : i32},
        %v10: !uunion {simulation.capture_kind = 2 : i32}) -> i64
        <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %init = simulation.aggregate.default : !ustruct_wide
      %a = simulation.ref.alloc %init : !ustruct_wide -> !simulation.ref<!ustruct_wide>
      %s0 = simulation.ref.subelement %a[[0]] : !simulation.ref<!ustruct_wide> -> !simulation.ref<i64>
      %s2 = simulation.ref.subelement %a[[2]] : !simulation.ref<!ustruct_wide> -> !simulation.ref<i144>
      %s10 = simulation.ref.subelement %a[[10]] : !simulation.ref<!ustruct_wide> -> !simulation.ref<!uunion>
      simulation.ref.store %v0 to %s0 : i64, !simulation.ref<i64>
      simulation.ref.store %v2 to %s2 : i144, !simulation.ref<i144>
      simulation.ref.store %v10 to %s10 : !uunion, !simulation.ref<!uunion>
      %r0 = simulation.ref.load %s0 : !simulation.ref<i64> -> i64
      simulation.return %r0 : i64
    }

    // Untagged and tagged unpacked unions stay unpromoted.
    // CHECK-LABEL: simulation.func @unpacked_unions_kept
    // CHECK: simulation.ref.subelement %{{.*}}{{\[\[0\]\]}}
    // CHECK: simulation.ref.subelement %{{.*}}{{\[\[1\]\]}}
    simulation.func @unpacked_unions_kept(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: i16 {simulation.capture_kind = 2 : i32}) -> i16
        <{entry_kind = 8 : i32, code_unit_id = 7 : i64}> {
      %i0 = simulation.aggregate.default : !uunion
      %a0 = simulation.ref.alloc %i0 : !uunion -> !simulation.ref<!uunion>
      %e0 = simulation.ref.subelement %a0[[0]] : !simulation.ref<!uunion> -> !simulation.ref<i16>
      simulation.ref.store %v to %e0 : i16, !simulation.ref<i16>
      %r0 = simulation.ref.load %e0 : !simulation.ref<i16> -> i16

      %i1 = simulation.aggregate.default : !uunion_tagged
      %a1 = simulation.ref.alloc %i1 : !uunion_tagged -> !simulation.ref<!uunion_tagged>
      %e1 = simulation.ref.subelement %a1[[1]] : !simulation.ref<!uunion_tagged> -> !simulation.ref<i16>
      simulation.ref.store %v to %e1 : i16, !simulation.ref<i16>
      simulation.return %r0 : i16
    }

    // Wide packed 2-state and 4-state locals (>128 bits) promote extract views
    // via PromotePackedLocalView on SimRefAllocOp.
    // CHECK-LABEL: simulation.func @wide_packed_extract_promotes
    // CHECK-NOT: simulation.ref.extract
    // CHECK-NOT: simulation.ref.dyn_extract
    // CHECK: simulation.return
    simulation.func @wide_packed_extract_promotes(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %idx: i64 {simulation.capture_kind = 2 : i32},
        %b2: i16 {simulation.capture_kind = 2 : i32},
        %b4: !simulation.logic<16> {simulation.capture_kind = 2 : i32}) -> i16
        <{entry_kind = 8 : i32, code_unit_id = 8 : i64}> {
      %z2 = arith.constant 0 : i144
      %a2 = simulation.ref.alloc %z2 : i144 -> !simulation.ref<i144>
      %x2 = simulation.ref.extract %a2 from 64 : !simulation.ref<i144> -> !simulation.ref<i16>
      %d2 = simulation.ref.dyn_extract %a2 from %idx : (!simulation.ref<i144>, i64) -> !simulation.ref<i16>
      simulation.ref.store %b2 to %x2 : i16, !simulation.ref<i16>
      %r2 = simulation.ref.load %d2 : !simulation.ref<i16> -> i16

      %z4 = simulation.logic.constant 0 : i144, 0 : i144 : !simulation.logic<144>
      %a4 = simulation.ref.alloc %z4 : !simulation.logic<144> -> !simulation.ref<!simulation.logic<144>>
      %x4 = simulation.ref.extract %a4 from 64 : !simulation.ref<!simulation.logic<144>> -> !simulation.ref<!simulation.logic<16>>
      %d4 = simulation.ref.dyn_extract %a4 from %idx : (!simulation.ref<!simulation.logic<144>>, i64) -> !simulation.ref<!simulation.logic<16>>
      simulation.ref.store %b4 to %x4 : !simulation.logic<16>, !simulation.ref<!simulation.logic<16>>
      %r4 = simulation.ref.load %d4 : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.return %r2 : i16
    }
  }
}
