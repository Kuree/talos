// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | talos-opt --test-talos-print-random-programs -o /dev/null 2>&1 | FileCheck %s

// A function gets the bits of a two-state vector that a part-select reads.
// Those that do not exist are 0 (IEEE 1800-2023 11.5.1), so v[3 +: 2] is {1'b0,
// v[3]}: the program reads a vector that is wider than v and shifts it.
//
//   module top;
//     function automatic bit low(bit [1:0] w);
//       return w[0];
//     endfunction
//     bit [3:0] v;
//     bit x;
//     int ok;
//     initial ok = std::randomize(v, x) with { x == low(v[3 +: 2]); };
//   endmodule

// CHECK: simulation.random.solve_wide:
// CHECK: PUSH_VARIABLE width 4{{$}}
// CHECK-NEXT: CAST width 4{{$}}
// CHECK-NEXT: STORE_VALUE width 4 operand 4{{$}}
// CHECK-NEXT: CAST width 5{{$}}
// CHECK-NEXT: PUSH_LITERAL width 66 flags 1 value 0x1{{$}}
// CHECK-NEXT: SHIFT_LEFT width 5{{$}}
// CHECK-NEXT: LOAD_VALUE width 66 operand 3{{$}}
// CHECK-NEXT: SHIFT_RIGHT width 5{{$}}
// CHECK-NEXT: CAST width 2{{$}}
// CHECK: EQ width 1{{$}}
// CHECK-NEXT: END_HARD
// CHECK: packed offset 0 width 4
// CHECK-NEXT: priority end {{[0-9]+}} reserved 0 references 0x18 arguments 0x8

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @s5.low <{hierarchical_name = "top.low", name = "low", node_id = 5 : i64, return_variable_path = "top.low.low", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.low::@s7.low, semantic_type = !talos.subroutine<(!talos.ranged_packed_array<1 : 0 x !bit>) -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 6 : i64}> {
            talos.sv.expression.element_select <{node_id = 7 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.low.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.low::@s6.w, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit>}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 9 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s6.w <{direction = 0 : i32, hierarchical_name = "top.low.w", name = "w", node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit>}> {
          }
          talos.sv.symbol.variable @s7.low <{hierarchical_name = "top.low.low", is_compiler_generated, name = "low", node_id = 11 : i64, semantic_type = !bit}> {
          }
        }
        talos.sv.symbol.variable @s8.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> {
        }
        talos.sv.symbol.variable @s9.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 13 : i64, semantic_type = !bit}> {
        }
        talos.sv.symbol.variable @s10.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 14 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.ok, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                talos.sv.constraint.list <{item_count = 1 : i64, node_id = 20 : i64}> {
                  talos.sv.constraint.expression <{is_soft = false, node_id = 21 : i64}> {
                    talos.sv.expression.binary_op <{node_id = 22 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.x, semantic_type = !bit}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "low", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 24 : i64, referenced_path = "top.low", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.low, semantic_type = !bit, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                        talos.sv.expression.range_select <{node_id = 25 : i64, selection_kind = 1 : i32, semantic_type = !talos.ranged_packed_array<4 : 3 x !bit>}> attributes {is_signed = false} {
                          talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.v, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> attributes {is_signed = false} {
                          }
                          talos.sv.expression.integer_literal <{constant_value = "3", node_id = 27 : i64, semantic_type = !int}> attributes {is_signed = true} {
                          }
                          talos.sv.expression.integer_literal <{constant_value = "2", node_id = 28 : i64, semantic_type = !int}> attributes {is_signed = true} {
                          }
                        }
                      }
                    }
                  }
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.v, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.empty_argument <{node_id = 31 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.x, semantic_type = !bit}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.empty_argument <{node_id = 34 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
