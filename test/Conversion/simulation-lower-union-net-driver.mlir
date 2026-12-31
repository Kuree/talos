// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// A continuous assignment to a member of an unpacked union on a net drives the
// bits of that member and leaves the others at z (IEEE 1800-2023 6.7.1, 7.3.1,
// 10.3.2). Covers union members (<=64, >64, >128), bit/element/field selects
// inside a member, and unions nested in a struct or array.

!bit = !talos.integral<1, false, true, 0 : 0, logic>
!int = !talos.integral<32, true, false, 31 : 0, int>
!byte = !talos.ranged_packed_array<7 : 0 x !bit>
!half = !talos.ranged_packed_array<3 : 0 x !bit>
!pair = !talos.ranged_unpacked_array<0 : 1 x !half>
!wide = !talos.ranged_packed_array<199 : 0 x !bit>
!mid = !talos.ranged_packed_array<69 : 0 x !bit>
!rec = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 2, 2, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !bit}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, type = !bit}]>
!large = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 200, 200, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !wide}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !mid}, {name = "c", ordinal = 2 : i32, packed_offset = 0 : i64, type = !rec}]>
!union = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !byte}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !half}, {name = "c", ordinal = 2 : i32, packed_offset = 0 : i64, type = !pair}]>
!struct = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 9, 9, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !bit}, {name = "u", ordinal = 1 : i32, packed_offset = 0 : i64, type = !union}]>
!array = !talos.ranged_unpacked_array<0 : 1 x !union>

!sb = !simulation.logic<1>
!sbyte = !simulation.packed_array<7 : 0 x !sb>
!shalf = !simulation.packed_array<3 : 0 x !sb>
!sunion = !simulation.unpacked_union<fields = [#simulation.field<name = "a", type = !sbyte, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !shalf, ordinal = 1, packedOffset = 0>, #simulation.field<name = "c", type = !simulation.unpacked_array<0 : 1 x !shalf>, ordinal = 2, packedOffset = 0>], isTagged = false>
!swide = !simulation.packed_array<199 : 0 x !sb>
!smid = !simulation.packed_array<69 : 0 x !sb>
!srec = !simulation.unpacked_struct<[#simulation.field<name = "x", type = !sb, ordinal = 0, packedOffset = 0>, #simulation.field<name = "y", type = !sb, ordinal = 1, packedOffset = 0>]>
!slarge = !simulation.unpacked_union<fields = [#simulation.field<name = "a", type = !swide, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !smid, ordinal = 1, packedOffset = 0>, #simulation.field<name = "c", type = !srec, ordinal = 2, packedOffset = 0>], isTagged = false>
!sstruct = !simulation.unpacked_struct<[#simulation.field<name = "x", type = !sb, ordinal = 0, packedOffset = 0>, #simulation.field<name = "u", type = !sunion, ordinal = 1, packedOffset = 0>]>
!sarray = !simulation.unpacked_array<0 : 1 x !sunion>

module {
  simulation.design @union_nets {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !sbyte design hierarchy "top.v"
    simulation.storage.decl 1 in 0 : !shalf design hierarchy "top.h"
    simulation.storage.decl 2 in 0 : !sb design hierarchy "top.s"
    simulation.storage.decl 3 in 0 : !swide design hierarchy "top.x"
    simulation.storage.decl 4 in 0 : !smid design hierarchy "top.m"
    simulation.net.decl 0 in 0 : !sunion design hierarchy "top.t"
    simulation.net.decl 1 in 0 : !sstruct design hierarchy "top.p"
    simulation.net.decl 2 in 0 : !sarray design hierarchy "top.r"
    simulation.net.decl 3 in 0 : !slarge design hierarchy "top.l"
    simulation.driver.decl 0 in 0 drives 0 : !sunion design
    simulation.driver.decl 1 in 0 drives 1 : !sstruct design
    simulation.driver.decl 2 in 0 drives 2 : !sarray design
    simulation.driver.decl 3 in 0 drives 3 : !slarge design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.u"

    // CHECK-LABEL: simulation.func @union_drivers(
    // member: t.a = v
    // CHECK: %[[P0:.*]] = simulation.driver.subelement %arg1{{\[\[}}0]]
    // CHECK: simulation.driver.drive %[[P0]] =
    // narrow_member: t.b = h
    // CHECK: %[[P1:.*]] = simulation.driver.subelement %arg1{{\[\[}}1]]
    // CHECK: simulation.driver.drive %[[P1]] =
    // bit_of_member: t.a[3] = s
    // CHECK: %[[M2:.*]] = simulation.driver.subelement %arg1{{\[\[}}0]]
    // CHECK: %[[P2:.*]] = simulation.driver.subelement %[[M2]]{{\[\[}}4]]
    // CHECK: simulation.driver.drive %[[P2]] =
    // element_of_member: t.c[1] = h
    // CHECK: %[[M3:.*]] = simulation.driver.subelement %arg1{{\[\[}}2]]
    // CHECK: %[[P3:.*]] = simulation.driver.subelement %[[M3]]{{\[\[}}1]]
    // CHECK: simulation.driver.drive %[[P3]] =
    // in_struct: p.u.a = v
    // CHECK: %[[M4:.*]] = simulation.driver.subelement %arg2{{\[\[}}1]]
    // CHECK: %[[P4:.*]] = simulation.driver.subelement %[[M4]]{{\[\[}}0]]
    // CHECK: simulation.driver.drive %[[P4]] =
    // in_array: r[1].a = v
    // CHECK: %[[M5:.*]] = simulation.driver.subelement %arg3{{\[\[}}1]]
    // CHECK: %[[P5:.*]] = simulation.driver.subelement %[[M5]]{{\[\[}}0]]
    // CHECK: simulation.driver.drive %[[P5]] =
    // over_128_bits: l.a = x
    // CHECK: %[[P6:.*]] = simulation.driver.subelement %arg4{{\[\[}}0]]
    // CHECK: simulation.driver.drive %[[P6]] =
    // over_64_bits: l.b = m
    // CHECK: %[[P7:.*]] = simulation.driver.subelement %arg4{{\[\[}}1]]
    // CHECK: simulation.driver.drive %[[P7]] =
    // member_of_struct_member: l.c.y = s
    // CHECK: %[[M8:.*]] = simulation.driver.subelement %arg4{{\[\[}}2]]
    // CHECK: %[[P8:.*]] = simulation.driver.subelement %[[M8]]{{\[\[}}1]]
    // CHECK: simulation.driver.drive %[[P8]] =
    simulation.func @union_drivers(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %t: !simulation.driver<!sunion> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64},
        %p: !simulation.driver<!sstruct> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64},
        %r: !simulation.driver<!sarray> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 2 : i64},
        %l: !simulation.driver<!slarge> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 3 : i64},
        %v: !simulation.ref<!sbyte> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %h: !simulation.ref<!shalf> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %s: !simulation.ref<!sb> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %x: !simulation.ref<!swide> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %m: !simulation.ref<!smid> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.t", argument = 1, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.p", argument = 2, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.r", argument = 3, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.l", argument = 4, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.v", argument = 5, kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.h", argument = 6, kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.s", argument = 7, kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.x", argument = 8, kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.m", argument = 9, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{node_id = 100 : i64, assignment_kind = 0 : i32, semantic_type = !byte}> {
        talos.sv.expression.member_access <{node_id = 101 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !byte}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "top.t", referenced_symbol = @t, semantic_type = !union}> {}
        }
        talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !byte}> {}
      }
      talos.sv.expression.assignment <{node_id = 200 : i64, assignment_kind = 0 : i32, semantic_type = !half}> {
        talos.sv.expression.member_access <{node_id = 201 : i64, referenced_path = "top.b", referenced_symbol = @b, semantic_type = !half}> attributes {field_ordinal = 1 : i64} {
          talos.sv.expression.named_value <{node_id = 202 : i64, referenced_path = "top.t", referenced_symbol = @t, semantic_type = !union}> {}
        }
        talos.sv.expression.named_value <{node_id = 203 : i64, referenced_path = "top.h", referenced_symbol = @h, semantic_type = !half}> {}
      }
      talos.sv.expression.assignment <{node_id = 300 : i64, assignment_kind = 0 : i32, semantic_type = !bit}> {
        talos.sv.expression.element_select <{node_id = 301 : i64, semantic_type = !bit}> {
          talos.sv.expression.member_access <{node_id = 303 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !byte}> attributes {field_ordinal = 0 : i64} {
            talos.sv.expression.named_value <{node_id = 304 : i64, referenced_path = "top.t", referenced_symbol = @t, semantic_type = !union}> {}
          }
          talos.sv.expression.integer_literal <{node_id = 302 : i64, constant_value = "3", semantic_type = !int}> attributes {is_signed = true} {}
        }
        talos.sv.expression.named_value <{node_id = 305 : i64, referenced_path = "top.s", referenced_symbol = @s, semantic_type = !bit}> {}
      }
      talos.sv.expression.assignment <{node_id = 400 : i64, assignment_kind = 0 : i32, semantic_type = !half}> {
        talos.sv.expression.element_select <{node_id = 401 : i64, semantic_type = !half}> {
          talos.sv.expression.member_access <{node_id = 403 : i64, referenced_path = "top.c", referenced_symbol = @c, semantic_type = !pair}> attributes {field_ordinal = 2 : i64} {
            talos.sv.expression.named_value <{node_id = 404 : i64, referenced_path = "top.t", referenced_symbol = @t, semantic_type = !union}> {}
          }
          talos.sv.expression.integer_literal <{node_id = 402 : i64, constant_value = "1", semantic_type = !int}> attributes {is_signed = true} {}
        }
        talos.sv.expression.named_value <{node_id = 405 : i64, referenced_path = "top.h", referenced_symbol = @h, semantic_type = !half}> {}
      }
      talos.sv.expression.assignment <{node_id = 500 : i64, assignment_kind = 0 : i32, semantic_type = !byte}> {
        talos.sv.expression.member_access <{node_id = 501 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !byte}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.member_access <{node_id = 502 : i64, referenced_path = "top.u", referenced_symbol = @u, semantic_type = !union}> attributes {field_ordinal = 1 : i64} {
            talos.sv.expression.named_value <{node_id = 503 : i64, referenced_path = "top.p", referenced_symbol = @p, semantic_type = !struct}> {}
          }
        }
        talos.sv.expression.named_value <{node_id = 504 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !byte}> {}
      }
      talos.sv.expression.assignment <{node_id = 600 : i64, assignment_kind = 0 : i32, semantic_type = !byte}> {
        talos.sv.expression.member_access <{node_id = 601 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !byte}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.element_select <{node_id = 602 : i64, semantic_type = !union}> {
            talos.sv.expression.named_value <{node_id = 604 : i64, referenced_path = "top.r", referenced_symbol = @r, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 603 : i64, constant_value = "1", semantic_type = !int}> attributes {is_signed = true} {}
          }
        }
        talos.sv.expression.named_value <{node_id = 605 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !byte}> {}
      }
      talos.sv.expression.assignment <{node_id = 700 : i64, assignment_kind = 0 : i32, semantic_type = !wide}> {
        talos.sv.expression.member_access <{node_id = 701 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !wide}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.named_value <{node_id = 702 : i64, referenced_path = "top.l", referenced_symbol = @l, semantic_type = !large}> {}
        }
        talos.sv.expression.named_value <{node_id = 703 : i64, referenced_path = "top.x", referenced_symbol = @x, semantic_type = !wide}> {}
      }
      talos.sv.expression.assignment <{node_id = 800 : i64, assignment_kind = 0 : i32, semantic_type = !mid}> {
        talos.sv.expression.member_access <{node_id = 801 : i64, referenced_path = "top.b", referenced_symbol = @b, semantic_type = !mid}> attributes {field_ordinal = 1 : i64} {
          talos.sv.expression.named_value <{node_id = 802 : i64, referenced_path = "top.l", referenced_symbol = @l, semantic_type = !large}> {}
        }
        talos.sv.expression.named_value <{node_id = 803 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !mid}> {}
      }
      talos.sv.expression.assignment <{node_id = 900 : i64, assignment_kind = 0 : i32, semantic_type = !bit}> {
        talos.sv.expression.member_access <{node_id = 901 : i64, referenced_path = "top.y", referenced_symbol = @y, semantic_type = !bit}> attributes {field_ordinal = 1 : i64} {
          talos.sv.expression.member_access <{node_id = 902 : i64, referenced_path = "top.c", referenced_symbol = @c, semantic_type = !rec}> attributes {field_ordinal = 2 : i64} {
            talos.sv.expression.named_value <{node_id = 903 : i64, referenced_path = "top.l", referenced_symbol = @l, semantic_type = !large}> {}
          }
        }
        talos.sv.expression.named_value <{node_id = 904 : i64, referenced_path = "top.s", referenced_symbol = @s, semantic_type = !bit}> {}
      }
      simulation.return
    }
  }
}
