// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 18.7: name resolution in an unrestricted inline constraint
// starts in the randomize() with object class and, when a name does not
// resolve there, continues in the scope containing the call. `a.randomize()
// with {j == i;}` inside a method of B therefore reads A's `j` off the
// randomize receiver and B's `i` off the enclosing `this` -- one constraint,
// two receivers.
module {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.A <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "A", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "A", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.A>, this_variable_path = "A::this", this_variable_symbol = @s1.$root::@s2::@s3.A::@s38.this}> {
        talos.sv.symbol.class_property @s4.j <{hierarchical_name = "A::j", name = "j", node_id = 4 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s38.this <{hierarchical_name = "A::this", is_compiler_generated, is_const, name = "this", node_id = 76 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.A>}> {
        }
      }
      talos.sv.type.class_type @s17.B <{bitstream_width = 64 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 25 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s17.B>, this_variable_path = "B::this", this_variable_symbol = @s1.$root::@s2::@s17.B::@s39.this}> {
        talos.sv.symbol.class_property @s18.a <{hierarchical_name = "B::a", name = "a", node_id = 26 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.A>}> {
        }
        talos.sv.symbol.class_property @s19.i <{hierarchical_name = "B::i", name = "i", node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.subroutine @s20.r <{hierarchical_name = "B::r", name = "r", node_id = 28 : i64, semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32, this_variable_path = "B::r.this", this_variable_symbol = @s1.$root::@s2::@s17.B::@s20.r::@s21.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.$unit", system_scope_path = "B::r", system_scope_symbol = @s1.$root::@s2::@s17.B::@s20.r}> attributes {is_signed = true} {
              talos.sv.constraint.list <{item_count = 1 : i64, node_id = 31 : i64}> {
                talos.sv.constraint.expression <{is_soft = false, node_id = 32 : i64}> {
                  talos.sv.expression.binary_op <{node_id = 33 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "A::j", referenced_symbol = @s1.$root::@s2::@s3.A::@s4.j, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "B::i", referenced_symbol = @s1.$root::@s2::@s17.B::@s19.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "B::a", referenced_symbol = @s1.$root::@s2::@s17.B::@s18.a, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.A>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.variable @s21.this <{hierarchical_name = "B::r.this", is_compiler_generated, is_const, name = "this", node_id = 37 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s17.B>}> {
          }
        }
        talos.sv.symbol.variable @s39.this <{hierarchical_name = "B::this", is_compiler_generated, is_const, name = "this", node_id = 77 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s17.B>}> {
        }
      }
    }
    talos.sv.symbol.instance @s34.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 58 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s35.m <{hierarchical_name = "m", name = "m", node_id = 59 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s36.b <{hierarchical_name = "m.b", lifetime = 1 : i32, name = "b", node_id = 60 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s17.B>}> {
        }
        talos.sv.symbol.procedural_block @s37 <{hierarchical_name = "m", node_id = 61 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 62 : i64}> {
            talos.sv.statement.list <{node_id = 63 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 64 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 65 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s17.B>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "m.b", referenced_symbol = @s1.$root::@s34.m::@s35.m::@s36.b, semantic_type = !talos.class_handle<@s1.$root::@s2::@s17.B>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.new_class <{is_super_class = false, node_id = 67 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s17.B>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 68 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 69 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.A>}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 70 : i64, referenced_path = "B::a", referenced_symbol = @s1.$root::@s2::@s17.B::@s18.a, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.A>}> attributes {is_signed = false, member_name = "a"} {
                    talos.sv.expression.named_value <{node_id = 71 : i64, referenced_path = "m.b", referenced_symbol = @s1.$root::@s34.m::@s35.m::@s36.b, semantic_type = !talos.class_handle<@s1.$root::@s2::@s17.B>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.new_class <{is_super_class = false, node_id = 72 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.A>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 73 : i64}> {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "r", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 74 : i64, referenced_path = "B::r", referenced_symbol = @s1.$root::@s2::@s17.B::@s20.r, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "m.b", referenced_symbol = @s1.$root::@s34.m::@s35.m::@s36.b, semantic_type = !talos.class_handle<@s1.$root::@s2::@s17.B>}> attributes {is_signed = false} {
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

// CHECK-LABEL: simulation.func private @unit_0
// The randomize receiver is loaded out of the enclosing object, and the
// constraint reads A's `j` off it while B's `i` still comes off `this`.
// CHECK: simulation.class.field_ref %arg1[@__talos_class_s17_B_field_0] : !simulation.class_handle<@__talos_class_s17_B> -> !simulation.managed_ref<!simulation.class_handle<@__talos_class_s3_A>, @__talos_class_s17_B>
// CHECK: %[[RECEIVER:.*]] = simulation.managed.load
// CHECK: simulation.class.field_ref %[[RECEIVER]][@__talos_class_s3_A_field_0] : !simulation.class_handle<@__talos_class_s3_A> -> !simulation.managed_ref<i32, @__talos_class_s3_A>
// CHECK: simulation.class.field_ref %arg1[@__talos_class_s17_B_field_1] : !simulation.class_handle<@__talos_class_s17_B> -> !simulation.managed_ref<i32, @__talos_class_s17_B>
