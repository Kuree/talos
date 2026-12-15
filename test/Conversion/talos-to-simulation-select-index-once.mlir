// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A part-select of a member of an array element is the target of one
// assignment: the function call in the element's index runs once, and the
// assignment writes the element it selects (IEEE 1800-2023 10.4.1). The
// select is made from the member reference captured for the target, not from
// a second evaluation of it.
//
//   module top;
//     int n; typedef struct {int x; logic [7:0] y;} us_t; us_t ua[4];
//     function int f(); n++; return n; endfunction
//     initial ua[f()].y[3:0] = 5;
//   endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[INDEX:.+]] = simulation.call @unit_0(
// CHECK-NOT: simulation.call
// CHECK: simulation.ref.array_element %arg1[%{{.+}}]
// CHECK-NEXT: simulation.ref.subelement
// CHECK-NEXT: simulation.ref.extract
// CHECK-NOT: simulation.call
// CHECK: simulation.return

!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!queue = !talos.queue<!int, 0>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.n <{hierarchical_name = "top.n", lifetime = 1 : i32, name = "n", node_id = 5 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s7.ua <{hierarchical_name = "top.ua", lifetime = 1 : i32, name = "ua", node_id = 7 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 3 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 40, 40, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>>}> {
        }
        talos.sv.symbol.subroutine @s8.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 8 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.f::@s9.f, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 9 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
              talos.sv.expression.unary_op <{node_id = 11 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.n, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.statement.return <{node_id = 13 : i64}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.n, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s9.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 15 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.range_select <{node_id = 19 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 20 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11::@s13.y, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "y", packed_offset = 32 : i64} {
                  talos.sv.expression.element_select <{node_id = 21 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 40, 40, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.ua", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.ua, semantic_type = !talos.ranged_unpacked_array<0 : 3 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 40, 40, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 23 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    }
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 24 : i64, semantic_type = !int}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.conversion <{node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "4'b101", is_implicit = true, is_signed = false} {
                talos.sv.expression.conversion <{node_id = 27 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "5", is_implicit = true, is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s11 <{hierarchical_name = "top", node_id = 29 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 40, 40, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> {
          talos.sv.symbol.field @s12.x <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.x", name = "x", node_id = 30 : i64, semantic_type = !int}> {
          }
          talos.sv.symbol.field @s13.y <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.y", name = "y", node_id = 31 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
          }
        }
      }
    }
  }
}

