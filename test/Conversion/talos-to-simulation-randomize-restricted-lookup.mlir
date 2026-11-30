// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 18.7 says that an explicit empty identifier list prevents
// unqualified names from beginning lookup in the randomized object's class.
// The semantic frontend must therefore resolve both shadowed bounds to these
// function formals. Verify that lowering specializes both captured formals to
// the call arguments 1 and 9, prunes their dead boundary arguments, and does
// not load the class property named "lo", whose value is -100.
// CHECK-LABEL: simulation.func private @{{.*}}(%arg0: !simulation.context
// CHECK-SAME: %arg1: !simulation.class_handle<@__talos_class_s3_C>
// CHECK-SAME: ) -> i32 <{
// CHECK-SAME: simulation.hierarchical_name = "restricted_empty"
// CHECK-NOT: arith.constant -100
// CHECK: arith.constant {simulation.rematerialized} 1 : i64
// CHECK: arith.constant {simulation.rematerialized} 9 : i64
// The receiver's evaluation validity accompanies each captured bound.
// CHECK: simulation.random.solve {{.*}} captures(%{{[^,]+}}, %c1_i64_{{[0-9]+}}, %{{[^,]+}}, %c9_i64_{{[0-9]+}})

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s10.this}> {
        talos.sv.symbol.class_property @s4.value <{hierarchical_name = "C::value", name = "value", node_id = 4 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.class_property @s5.lo <{hierarchical_name = "C::lo", name = "lo", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "-100", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s7.randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 7 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 8 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s8.pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 10 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s9.post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 12 : i64}> {
          }
        }
        talos.sv.symbol.variable @s10.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 13 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
      talos.sv.symbol.subroutine @s11.restricted_empty <{hierarchical_name = "restricted_empty", name = "restricted_empty", node_id = 14 : i64, return_variable_path = "restricted_empty.restricted_empty", return_variable_symbol = @s1.$root::@s2::@s11.restricted_empty::@s15.restricted_empty, semantic_type = !talos.subroutine<(!talos.class_handle<@s1.$root::@s2::@s3.C>, !talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.statement.return <{node_id = 15 : i64}> {
          talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.$unit", system_scope_path = "restricted_empty", system_scope_symbol = @s1.$root::@s2::@s11.restricted_empty}> attributes {is_signed = true} {
            talos.sv.constraint.list <{item_count = 2 : i64, node_id = 17 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 18 : i64}> {
                talos.sv.expression.binary_op <{node_id = 19 : i64, operator_kind = 14 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 20 : i64, referenced_path = "C::value", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 63 : i64, is_signed = true, packed_offset = 4294967296 : i64} {
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "restricted_empty.object", referenced_symbol = @s1.$root::@s2::@s11.restricted_empty::@s12.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "restricted_empty.lo", referenced_symbol = @s1.$root::@s2::@s11.restricted_empty::@s13.lo, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 23 : i64}> {
                talos.sv.expression.binary_op <{node_id = 24 : i64, operator_kind = 16 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 25 : i64, referenced_path = "C::value", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 63 : i64, is_signed = true, packed_offset = 4294967296 : i64} {
                    talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "restricted_empty.object", referenced_symbol = @s1.$root::@s2::@s11.restricted_empty::@s12.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "restricted_empty.hi", referenced_symbol = @s1.$root::@s2::@s11.restricted_empty::@s14.hi, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
            talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "restricted_empty.object", referenced_symbol = @s1.$root::@s2::@s11.restricted_empty::@s12.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.formal_argument @s12.object <{direction = 0 : i32, hierarchical_name = "restricted_empty.object", name = "object", node_id = 29 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
        talos.sv.symbol.formal_argument @s13.lo <{direction = 0 : i32, hierarchical_name = "restricted_empty.lo", name = "lo", node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.formal_argument @s14.hi <{direction = 0 : i32, hierarchical_name = "restricted_empty.hi", name = "hi", node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s15.restricted_empty <{hierarchical_name = "restricted_empty.restricted_empty", is_compiler_generated, name = "restricted_empty", node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
      }
    }
    talos.sv.symbol.instance @s16.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 33 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s17.top <{hierarchical_name = "top", name = "top", node_id = 34 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s18.object <{hierarchical_name = "top.object", lifetime = 1 : i32, name = "object", node_id = 35 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 36 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          }
        }
        talos.sv.symbol.procedural_block @s19 <{hierarchical_name = "top", node_id = 37 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 38 : i64}> {
            talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "restricted_empty", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 39 : i64, referenced_path = "restricted_empty", referenced_symbol = @s1.$root::@s2::@s11.restricted_empty, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.object", referenced_symbol = @s1.$root::@s16.top::@s17.top::@s18.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "9", node_id = 42 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}
