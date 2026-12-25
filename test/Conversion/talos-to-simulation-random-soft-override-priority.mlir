// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | talos-opt --test-talos-print-random-programs -o /dev/null 2>&1 | FileCheck %s

// A constraint block that overrides one of the superclass belongs to the
// derived class, and its soft constraints have a higher priority than all those
// of the superclass (IEEE 1800-2023 18.5.2, 18.5.13.1): d == 1 of B::first has
// the priority 1 and d == 0 of A::second the priority 0.
//
//   module top;
//     class A;
//       rand bit d;
//       constraint first { soft d == 1; }
//       constraint second { soft d == 0; }
//     endclass
//     class B extends A;
//       constraint first { soft d == 1; }
//     endclass
//     B b;
//     int ok;
//     initial ok = b.randomize() with { d inside {0, 1}; };
//   endmodule

// CHECK: simulation.random.solve:
// CHECK: PUSH_LITERAL width 32 value 0{{$}}
// CHECK: LOGICAL_OR width 1{{$}}
// CHECK-NEXT: END_HARD
// CHECK: PUSH_LITERAL width 32 value 0{{$}}
// CHECK-NEXT: EQ width 1{{$}}
// CHECK-NEXT: END_SOFT width 1 operand 1{{$}}
// CHECK: PUSH_LITERAL width 32 value 1{{$}}
// CHECK-NEXT: EQ width 1{{$}}
// CHECK-NEXT: END_SOFT width 1 auxiliary 1{{$}}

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
        talos.sv.type.class_type @s5.A <{bitstream_width = 1 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.A", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "A", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.A>, this_variable_path = "top.A::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.A::@s43.this}> {
          talos.sv.symbol.class_property @s6.d <{hierarchical_name = "top.A::d", name = "d", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !bit}> {
          }
          talos.sv.symbol.constraint_block @s7.first <{hierarchical_name = "top.A::first", name = "first", node_id = 7 : i64, this_variable_path = "top.A::first.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.A::@s7.first::@s8.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 8 : i64}> {
              talos.sv.constraint.expression <{is_soft = true, node_id = 9 : i64}> {
                talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.A::d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.A::@s6.d, semantic_type = !bit}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 14 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
            }
            talos.sv.symbol.variable @s8.this <{hierarchical_name = "top.A::first.this", is_compiler_generated, is_const, name = "this", node_id = 15 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.A>}> {
            }
          }
          talos.sv.symbol.constraint_block @s9.second <{hierarchical_name = "top.A::second", name = "second", node_id = 16 : i64, this_variable_path = "top.A::second.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.A::@s9.second::@s10.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 17 : i64}> {
              talos.sv.constraint.expression <{is_soft = true, node_id = 18 : i64}> {
                talos.sv.expression.binary_op <{node_id = 19 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.A::d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.A::@s6.d, semantic_type = !bit}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 22 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {folded_constant = "32'd0", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 23 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
            }
            talos.sv.symbol.variable @s10.this <{hierarchical_name = "top.A::second.this", is_compiler_generated, is_const, name = "this", node_id = 24 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.A>}> {
            }
          }
          talos.sv.symbol.variable @s43.this <{hierarchical_name = "top.A::this", is_compiler_generated, is_const, name = "this", node_id = 95 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.A>}> {
          }
        }
        talos.sv.type.class_type @s23.B <{base_class = !talos.class_handle<@s1.$root::@s4.top::@s5.A>, bitstream_width = 1 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 45 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s23.B>, this_variable_path = "top.B::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s23.B::@s44.this}> {
          talos.sv.source.class_extends <{base_definition = @s1.$root::@s3.top::@s4.top::@s5.A, node_id = 46 : i64}> {
          }
          talos.sv.symbol.transparent_member @s24.second <{hierarchical_name = "top.B::second", name = "second", node_id = 47 : i64}> {
          }
          talos.sv.symbol.transparent_member @s25.d <{hierarchical_name = "top.B::d", name = "d", node_id = 48 : i64}> {
          }
          talos.sv.symbol.constraint_block @s26.first <{hierarchical_name = "top.B::first", name = "first", node_id = 49 : i64, this_variable_path = "top.B::first.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s23.B::@s26.first::@s27.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 50 : i64}> {
              talos.sv.constraint.expression <{is_soft = true, node_id = 51 : i64}> {
                talos.sv.expression.binary_op <{node_id = 52 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 53 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.A::d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.A::@s6.d, semantic_type = !bit}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 55 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 56 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
            }
            talos.sv.symbol.variable @s27.this <{hierarchical_name = "top.B::first.this", is_compiler_generated, is_const, name = "this", node_id = 57 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s23.B>}> {
            }
          }
          talos.sv.symbol.variable @s44.this <{hierarchical_name = "top.B::this", is_compiler_generated, is_const, name = "this", node_id = 96 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s23.B>}> {
          }
        }
        talos.sv.symbol.variable @s40.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 78 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s23.B>}> {
        }
        talos.sv.symbol.variable @s41.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 79 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s42 <{hierarchical_name = "top", node_id = 80 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 81 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 82 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s41.ok, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 84 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                talos.sv.constraint.list <{item_count = 1 : i64, node_id = 85 : i64}> {
                  talos.sv.constraint.expression <{is_soft = false, node_id = 86 : i64}> {
                    talos.sv.expression.inside <{item_count = 2 : i64, node_id = 87 : i64, semantic_type = !logic}> attributes {is_signed = false} {
                      talos.sv.expression.conversion <{node_id = 88 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.A::d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.A::@s6.d, semantic_type = !bit}> attributes {is_signed = false} {
                        }
                      }
                      talos.sv.expression.conversion <{node_id = 90 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {folded_constant = "32'd0", is_implicit = true, is_signed = false, zero_extends} {
                        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 91 : i64, semantic_type = !int}> attributes {is_signed = true} {
                        }
                      }
                      talos.sv.expression.conversion <{node_id = 92 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false, zero_extends} {
                        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 93 : i64, semantic_type = !int}> attributes {is_signed = true} {
                        }
                      }
                    }
                  }
                }
                talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s40.b, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s23.B>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}
