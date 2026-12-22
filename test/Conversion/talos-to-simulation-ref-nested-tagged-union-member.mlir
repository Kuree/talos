// RUN: talos-opt %s --lower-talos-to-sim | FileCheck %s

// A member of a tagged union that follows a nested tagged union lies after the
// payload and the tag of the nested one, with no padding up to a whole byte:
// the 1-bit void and 32-bit members, and a 2-bit tag. The ref argument writes
// the member there (IEEE 1800-2023 7.3.2, 13.5.2).

!bit4 = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!bit32 = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!inner = !talos.source_aggregate<"top", false, true, true, false, false, false, 0, 32, 32, 0, [{name = "V", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.void}, {name = "I", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !bit32}]>
!pair = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !bit4}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !bit4}]>
!outer = !talos.source_aggregate<"top", false, true, true, false, false, false, 0, 32, 32, 0, [{name = "T", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !inner}, {name = "S", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !pair}]>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @s7.f <{hierarchical_name = "top.f", name = "f", node_id = 7 : i64, semantic_type = !talos.subroutine<(!outer) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            // CHECK: simulation.reference_path.aggregate_slice
            // CHECK-SAME: bit_offset = 35 : i64, bit_width = 8 : i64
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !bit4}> attributes {is_signed = false} {
              talos.sv.expression.member_access <{node_id = 22 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14::@s15.a, semantic_type = !bit4}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 0 : i64} {
                talos.sv.expression.member_access <{node_id = 10 : i64, referenced_path = "top.S", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9::@s11.S, semantic_type = !pair}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "S", packed_offset = 0 : i64} {
                  talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.f.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.f::@s8.t, semantic_type = !outer}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "4'b1001", node_id = 12 : i64, semantic_type = !bit4}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s8.t <{direction = 3 : i32, hierarchical_name = "top.f.t", name = "t", node_id = 13 : i64, semantic_type = !outer}> {
          }
        }
        talos.sv.symbol.variable @s12.u <{hierarchical_name = "top.u", lifetime = 1 : i32, name = "u", node_id = 17 : i64, semantic_type = !outer}> {
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 18 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 20 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.u, semantic_type = !outer}> attributes {is_signed = false} {
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s14 <{hierarchical_name = "top", node_id = 23 : i64, semantic_type = !pair}> {
          talos.sv.symbol.field @s15.a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 24 : i64, semantic_type = !bit4}> {
          }
          talos.sv.symbol.field @s16.b <{bit_offset = 4 : i64, field_index = 1 : i64, hierarchical_name = "top.b", name = "b", node_id = 25 : i64, semantic_type = !bit4}> {
          }
        }
        talos.sv.type.unpacked_union_type @s9 <{hierarchical_name = "top", node_id = 14 : i64, semantic_type = !outer}> {
          talos.sv.symbol.field @s10.T <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.T", name = "T", node_id = 15 : i64, semantic_type = !inner}> {
          }
          talos.sv.symbol.field @s11.S <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.S", name = "S", node_id = 16 : i64, semantic_type = !pair}> {
          }
        }
      }
    }
  }
}
