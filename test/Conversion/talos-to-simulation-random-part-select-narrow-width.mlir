// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The width of an indexed part-select is a positive constant (IEEE 1800-2023
// 11.5.1), also where its own type is so narrow that the highest bit of the
// value is set: 2'b10 is 2 and not -2. Only i = 0 selects two bits of v that
// exist, so that the compiler finds the one solution.
//
//   module top;
//     bit [1:0] v;
//     bit i;
//     int ok;
//     initial ok = std::randomize(v, i) with { v[i +: 2'b10] == 2'b11; };
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: simulation.random.solve
// CHECK: simulation.ref.store %c1_i32{{.*}} to %arg3 : i32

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
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit>}> {
        }
        talos.sv.symbol.variable @s6.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 6 : i64, semantic_type = !bit}> {
        }
        talos.sv.symbol.variable @s7.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 7 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.ok, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                talos.sv.constraint.list <{item_count = 1 : i64, node_id = 13 : i64}> {
                  talos.sv.constraint.expression <{is_soft = false, node_id = 14 : i64}> {
                    talos.sv.expression.binary_op <{node_id = 15 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                      talos.sv.expression.range_select <{node_id = 16 : i64, selection_kind = 1 : i32, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit>}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit>}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.i, semantic_type = !bit}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit>}> attributes {is_signed = false} {
                        }
                      }
                      talos.sv.expression.integer_literal <{constant_value = "2'b11", node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.empty_argument <{node_id = 23 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.i, semantic_type = !bit}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.empty_argument <{node_id = 26 : i64, semantic_type = !bit}> attributes {is_signed = false} {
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
