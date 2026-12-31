// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | talos-opt --test-talos-print-random-programs -o /dev/null 2>&1 | FileCheck %s

// The weight of a dist can be a four-state variable (IEEE 1800-2023 18.5.3). An
// x or z in it makes the call fail before the solver runs, so that the program
// captures a two-state weight.
//
//   module top;
//     bit x;
//     logic [2:0] w;
//     int ok;
//     initial ok = std::randomize(x) with { x dist {0 := 1, 1 := w}; };
//   endmodule

// CHECK: simulation.random.solve:
// CHECK: PUSH_CAPTURE width 64 operand 1{{$}}
// CHECK: PUSH_CAPTURE width 1 operand 2{{$}}
// CHECK-NEXT: END_HARD
// CHECK: dist group 0 {{.*}} lower 1 cardinality 1 item 1 capture 1

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 5 : i64, semantic_type = !bit}> {
        }
        talos.sv.symbol.variable @s6.w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !logic>}> {
        }
        talos.sv.symbol.variable @s7.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 7 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.ok, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                talos.sv.constraint.list <{item_count = 1 : i64, node_id = 13 : i64}> {
                  talos.sv.constraint.expression <{is_soft = false, node_id = 14 : i64}> {
                    talos.sv.expression.dist <{default_weight_kind = 0 : i64, has_default_weight = false, item_count = 2 : i64, item_has_weight = array<i64: 1, 1>, item_weight_kinds = array<i64: 0, 0>, node_id = 15 : i64, semantic_type = !logic}> attributes {is_signed = false} {
                      talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.x, semantic_type = !bit}> attributes {is_signed = false} {
                        }
                      }
                      talos.sv.expression.conversion <{node_id = 18 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {folded_constant = "32'd0", is_implicit = true, is_signed = false, zero_extends} {
                        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {
                        }
                      }
                      talos.sv.expression.integer_literal <{constant_value = "1", node_id = 20 : i64, semantic_type = !int}> attributes {is_signed = true} {
                      }
                      talos.sv.expression.conversion <{node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false, zero_extends} {
                        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 22 : i64, semantic_type = !int}> attributes {is_signed = true} {
                        }
                      }
                      talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.w, semantic_type = !talos.ranged_packed_array<2 : 0 x !logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.x, semantic_type = !bit}> attributes {is_signed = false} {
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
