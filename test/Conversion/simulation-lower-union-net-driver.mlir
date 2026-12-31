// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// A continuous assignment to a member of an unpacked union on a net drives the
// bits of that member and leaves the others at z (IEEE 1800-2023 6.7.1, 7.3.1,
// 10.3.2). The union can lie in a structure or an array, the member can be an
// aggregate, and a select can follow.

!bit = !talos.integral<1, false, true, 0 : 0, logic>
!byte = !talos.ranged_packed_array<7 : 0 x !bit>
!half = !talos.ranged_packed_array<3 : 0 x !bit>
!pair = !talos.ranged_unpacked_array<0 : 1 x !half>
!wide = !talos.ranged_packed_array<199 : 0 x !bit>
!middle = !talos.ranged_packed_array<69 : 0 x !bit>
!record = !talos.source_aggregate<"top", false, false, false, false, false, false,
    0, 2, 2, 0, [
      {name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !bit},
      {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, type = !bit}
    ]>
!large = !talos.source_aggregate<"top", false, true, false, false, false, false,
    0, 200, 200, 0, [
      {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !wide},
      {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !middle},
      {name = "c", ordinal = 2 : i32, packed_offset = 0 : i64, type = !record}
    ]>
!union = !talos.source_aggregate<"top", false, true, false, false, false, false,
    0, 8, 8, 0, [
      {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !byte},
      {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !half},
      {name = "c", ordinal = 2 : i32, packed_offset = 0 : i64, type = !pair}
    ]>
!struct = !talos.source_aggregate<"top", false, false, false, false, false, false,
    0, 9, 9, 0, [
      {name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !bit},
      {name = "u", ordinal = 1 : i32, packed_offset = 0 : i64, type = !union}
    ]>
!array = !talos.ranged_unpacked_array<0 : 1 x !union>

!sim_bit = !simulation.logic<1>
!sim_byte = !simulation.packed_array<7 : 0 x !sim_bit>
!sim_half = !simulation.packed_array<3 : 0 x !sim_bit>
!sim_union = !simulation.unpacked_union<fields = [
    #simulation.field<name = "a", type = !sim_byte, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "b", type = !sim_half, ordinal = 1, packedOffset = 0>,
    #simulation.field<name = "c", type = !simulation.unpacked_array<0 : 1 x !sim_half>, ordinal = 2, packedOffset = 0>
  ], isTagged = false>
!sim_wide = !simulation.packed_array<199 : 0 x !sim_bit>
!sim_middle = !simulation.packed_array<69 : 0 x !sim_bit>
!sim_record = !simulation.unpacked_struct<[
    #simulation.field<name = "x", type = !sim_bit, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "y", type = !sim_bit, ordinal = 1, packedOffset = 0>]>
!sim_large = !simulation.unpacked_union<fields = [
    #simulation.field<name = "a", type = !sim_wide, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "b", type = !sim_middle, ordinal = 1, packedOffset = 0>,
    #simulation.field<name = "c", type = !sim_record, ordinal = 2, packedOffset = 0>
  ], isTagged = false>
!sim_struct = !simulation.unpacked_struct<[
    #simulation.field<name = "x", type = !sim_bit, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "u", type = !sim_union, ordinal = 1, packedOffset = 0>]>
!sim_array = !simulation.unpacked_array<0 : 1 x !sim_union>

module {
  simulation.design @union_nets {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !sim_byte design hierarchy "top.v"
    simulation.storage.decl 1 in 0 : !sim_half design hierarchy "top.h"
    simulation.storage.decl 2 in 0 : !sim_bit design hierarchy "top.s"
    simulation.storage.decl 3 in 0 : !sim_wide design hierarchy "top.x"
    simulation.storage.decl 4 in 0 : !sim_middle design hierarchy "top.m"
    simulation.net.decl 3 in 0 : !sim_large design hierarchy "top.l"
    simulation.driver.decl 3 in 0 drives 3 : !sim_large design
    simulation.net.decl 0 in 0 : !sim_union design hierarchy "top.t"
    simulation.net.decl 1 in 0 : !sim_struct design hierarchy "top.p"
    simulation.net.decl 2 in 0 : !sim_array design hierarchy "top.r"
    simulation.driver.decl 0 in 0 drives 0 : !sim_union design
    simulation.driver.decl 1 in 0 drives 1 : !sim_struct design
    simulation.driver.decl 2 in 0 drives 2 : !sim_array design
    simulation.code_unit.decl 9400011 in 0 continuous hierarchy "top.over_128_bits"
    simulation.code_unit.decl 9400012 in 0 continuous hierarchy "top.over_64_bits"
    simulation.code_unit.decl 9400013 in 0 continuous hierarchy "top.member_of_struct_member"
    simulation.code_unit.decl 9400001 in 0 continuous hierarchy "top.member"
    simulation.code_unit.decl 9400002 in 0 continuous hierarchy "top.narrow_member"
    simulation.code_unit.decl 9400003 in 0 continuous hierarchy "top.bit_of_member"
    simulation.code_unit.decl 9400004 in 0 continuous hierarchy "top.element_of_member"
    simulation.code_unit.decl 9400005 in 0 continuous hierarchy "top.in_struct"
    simulation.code_unit.decl 9400006 in 0 continuous hierarchy "top.in_array"

    // CHECK-LABEL: simulation.func @member(
    // CHECK: %[[PART:.*]] = simulation.driver.subelement %arg1{{\[\[}}0]]
    // CHECK: simulation.driver.drive %[[PART]] =
    simulation.func @member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!sim_union> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64},
        %in: !simulation.ref<!sim_byte> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9400001 : i64}> attributes {
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.t", argument = 1, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.v", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{node_id = 100 : i64, assignment_kind = 0 : i32, semantic_type = !byte}> {
        talos.sv.expression.member_access <{node_id = 101 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !byte}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "top.t", referenced_symbol = @t, semantic_type = !union}> {}
        }
        talos.sv.expression.named_value <{node_id = 109 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !byte}> {}
      }
      simulation.return
    }

    // CHECK-LABEL: simulation.func @narrow_member(
    // CHECK: %[[PART:.*]] = simulation.driver.subelement %arg1{{\[\[}}1]]
    // CHECK: simulation.driver.drive %[[PART]] =
    simulation.func @narrow_member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!sim_union> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64},
        %in: !simulation.ref<!sim_half> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9400002 : i64}> attributes {
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.t", argument = 1, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.h", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{node_id = 200 : i64, assignment_kind = 0 : i32, semantic_type = !half}> {
        talos.sv.expression.member_access <{node_id = 201 : i64, referenced_path = "top.b", referenced_symbol = @b, semantic_type = !half}> attributes {field_ordinal = 1 : i64} {
          talos.sv.expression.named_value <{node_id = 202 : i64, referenced_path = "top.t", referenced_symbol = @t, semantic_type = !union}> {}
        }
        talos.sv.expression.named_value <{node_id = 209 : i64, referenced_path = "top.h", referenced_symbol = @h, semantic_type = !half}> {}
      }
      simulation.return
    }

    // CHECK-LABEL: simulation.func @bit_of_member(
    // CHECK: %[[MEMBER:.*]] = simulation.driver.subelement %arg1{{\[\[}}0]]
    // CHECK: %[[PART:.*]] = simulation.driver.subelement %[[MEMBER]]{{\[\[}}4]]
    // CHECK: simulation.driver.drive %[[PART]] =
    simulation.func @bit_of_member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!sim_union> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64},
        %in: !simulation.ref<!sim_bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9400003 : i64}> attributes {
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.t", argument = 1, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.s", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{node_id = 300 : i64, assignment_kind = 0 : i32, semantic_type = !bit}> {
        talos.sv.expression.element_select <{node_id = 301 : i64, semantic_type = !bit}> {
          talos.sv.expression.member_access <{node_id = 303 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !byte}> attributes {field_ordinal = 0 : i64} {
            talos.sv.expression.named_value <{node_id = 304 : i64, referenced_path = "top.t", referenced_symbol = @t, semantic_type = !union}> {}
          }
          talos.sv.expression.integer_literal <{node_id = 302 : i64, constant_value = "3", semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
        }
        talos.sv.expression.named_value <{node_id = 309 : i64, referenced_path = "top.s", referenced_symbol = @s, semantic_type = !bit}> {}
      }
      simulation.return
    }

    // CHECK-LABEL: simulation.func @element_of_member(
    // CHECK: %[[OUTER:.*]] = simulation.driver.subelement %arg1{{\[\[}}2]]
    // CHECK: %[[PART:.*]] = simulation.driver.subelement %[[OUTER]]{{\[\[}}1]]
    // CHECK: simulation.driver.drive %[[PART]] =
    simulation.func @element_of_member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!sim_union> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64},
        %in: !simulation.ref<!sim_half> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9400004 : i64}> attributes {
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.t", argument = 1, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.h", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{node_id = 400 : i64, assignment_kind = 0 : i32, semantic_type = !half}> {
        talos.sv.expression.element_select <{node_id = 401 : i64, semantic_type = !half}> {
          talos.sv.expression.member_access <{node_id = 403 : i64, referenced_path = "top.c", referenced_symbol = @c, semantic_type = !pair}> attributes {field_ordinal = 2 : i64} {
            talos.sv.expression.named_value <{node_id = 404 : i64, referenced_path = "top.t", referenced_symbol = @t, semantic_type = !union}> {}
          }
          talos.sv.expression.integer_literal <{node_id = 402 : i64, constant_value = "1", semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
        }
        talos.sv.expression.named_value <{node_id = 409 : i64, referenced_path = "top.h", referenced_symbol = @h, semantic_type = !half}> {}
      }
      simulation.return
    }

    // CHECK-LABEL: simulation.func @in_struct(
    // CHECK: %[[OUTER:.*]] = simulation.driver.subelement %arg1{{\[\[}}1]]
    // CHECK: %[[PART:.*]] = simulation.driver.subelement %[[OUTER]]{{\[\[}}0]]
    // CHECK: simulation.driver.drive %[[PART]] =
    simulation.func @in_struct(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!sim_struct> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64},
        %in: !simulation.ref<!sim_byte> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9400005 : i64}> attributes {
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.p", argument = 1, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.v", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{node_id = 500 : i64, assignment_kind = 0 : i32, semantic_type = !byte}> {
        talos.sv.expression.member_access <{node_id = 501 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !byte}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.member_access <{node_id = 502 : i64, referenced_path = "top.u", referenced_symbol = @u, semantic_type = !union}> attributes {field_ordinal = 1 : i64} {
            talos.sv.expression.named_value <{node_id = 503 : i64, referenced_path = "top.p", referenced_symbol = @p, semantic_type = !struct}> {}
          }
        }
        talos.sv.expression.named_value <{node_id = 509 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !byte}> {}
      }
      simulation.return
    }

    // CHECK-LABEL: simulation.func @in_array(
    // CHECK: %[[OUTER:.*]] = simulation.driver.subelement %arg1{{\[\[}}1]]
    // CHECK: %[[PART:.*]] = simulation.driver.subelement %[[OUTER]]{{\[\[}}0]]
    // CHECK: simulation.driver.drive %[[PART]] =
    simulation.func @in_array(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!sim_array> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 2 : i64},
        %in: !simulation.ref<!sim_byte> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9400006 : i64}> attributes {
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.r", argument = 1, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.v", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{node_id = 600 : i64, assignment_kind = 0 : i32, semantic_type = !byte}> {
        talos.sv.expression.member_access <{node_id = 601 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !byte}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.element_select <{node_id = 602 : i64, semantic_type = !union}> {
            talos.sv.expression.named_value <{node_id = 604 : i64, referenced_path = "top.r", referenced_symbol = @r, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 603 : i64, constant_value = "1", semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
        }
        talos.sv.expression.named_value <{node_id = 609 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !byte}> {}
      }
      simulation.return
    }

    // CHECK-LABEL: simulation.func @over_128_bits(
    // CHECK: %[[PART:.*]] = simulation.driver.subelement %arg1{{\[\[}}0]]
    // CHECK: simulation.driver.drive %[[PART]] =
    simulation.func @over_128_bits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!sim_large> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 3 : i64},
        %in: !simulation.ref<!sim_wide> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9400011 : i64}> attributes {
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.l", argument = 1, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.x", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{node_id = 1100 : i64, assignment_kind = 0 : i32, semantic_type = !wide}> {
        talos.sv.expression.member_access <{node_id = 1101 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !wide}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.named_value <{node_id = 1102 : i64, referenced_path = "top.l", referenced_symbol = @l, semantic_type = !large}> {}
        }
        talos.sv.expression.named_value <{node_id = 1109 : i64, referenced_path = "top.x", referenced_symbol = @x, semantic_type = !wide}> {}
      }
      simulation.return
    }

    // CHECK-LABEL: simulation.func @over_64_bits(
    // CHECK: %[[PART:.*]] = simulation.driver.subelement %arg1{{\[\[}}1]]
    // CHECK: simulation.driver.drive %[[PART]] =
    simulation.func @over_64_bits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!sim_large> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 3 : i64},
        %in: !simulation.ref<!sim_middle> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9400012 : i64}> attributes {
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.l", argument = 1, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.m", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{node_id = 1200 : i64, assignment_kind = 0 : i32, semantic_type = !middle}> {
        talos.sv.expression.member_access <{node_id = 1201 : i64, referenced_path = "top.b", referenced_symbol = @b, semantic_type = !middle}> attributes {field_ordinal = 1 : i64} {
          talos.sv.expression.named_value <{node_id = 1202 : i64, referenced_path = "top.l", referenced_symbol = @l, semantic_type = !large}> {}
        }
        talos.sv.expression.named_value <{node_id = 1209 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !middle}> {}
      }
      simulation.return
    }

    // CHECK-LABEL: simulation.func @member_of_struct_member(
    // CHECK: %[[OUTER:.*]] = simulation.driver.subelement %arg1{{\[\[}}2]]
    // CHECK: %[[PART:.*]] = simulation.driver.subelement %[[OUTER]]{{\[\[}}1]]
    // CHECK: simulation.driver.drive %[[PART]] =
    simulation.func @member_of_struct_member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!sim_large> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 3 : i64},
        %in: !simulation.ref<!sim_bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9400013 : i64}> attributes {
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.l", argument = 1, kind = lvalue_only, copyOut = false>,
            #simulation.argument_binding<path = "top.s", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{node_id = 1300 : i64, assignment_kind = 0 : i32, semantic_type = !bit}> {
        talos.sv.expression.member_access <{node_id = 1301 : i64, referenced_path = "top.y", referenced_symbol = @y, semantic_type = !bit}> attributes {field_ordinal = 1 : i64} {
                  talos.sv.expression.member_access <{node_id = 1302 : i64, referenced_path = "top.c", referenced_symbol = @c, semantic_type = !record}> attributes {field_ordinal = 2 : i64} {
          talos.sv.expression.named_value <{node_id = 1303 : i64, referenced_path = "top.l", referenced_symbol = @l, semantic_type = !large}> {}
        }
        }
        talos.sv.expression.named_value <{node_id = 1309 : i64, referenced_path = "top.s", referenced_symbol = @s, semantic_type = !bit}> {}
      }
      simulation.return
    }
  }
}
