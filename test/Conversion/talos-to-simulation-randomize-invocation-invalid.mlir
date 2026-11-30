// RUN: %split-file %s %t
// RUN: not talos-opt %t/unrelated-property.mlir --talos-sim-prepare -o /dev/null 2>&1 | FileCheck %s --check-prefix=UNRELATED-PROPERTY
// RUN: not talos-opt %t/expression-property.mlir --talos-sim-prepare -o /dev/null 2>&1 | FileCheck %s --check-prefix=EXPRESSION-PROPERTY
// RUN: not talos-opt %t/std-randomize.mlir --talos-sim-prepare -o /dev/null 2>&1 | FileCheck %s --check-prefix=STD-RANDOMIZE

// UNRELATED-PROPERTY: error: randomize property argument does not belong to the receiver class hierarchy
// EXPRESSION-PROPERTY: error: randomize property argument must be a class property name
// STD-RANDOMIZE: error: std::randomize arguments must be variable identifiers

//--- expression-property.mlir

module {
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.C <{bitstream_width = 1 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s5.this}> {
        talos.sv.symbol.class_property @s4.x <{hierarchical_name = "C::x", name = "x", node_id = 4 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s5.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
      talos.sv.symbol.variable @s6.object <{hierarchical_name = "object", lifetime = 1 : i32, name = "object", node_id = 6 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
      }
      talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> {
        talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "object", referenced_symbol = @s1.$root::@s2::@s6.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
      }
    }
  }
}

//--- unrelated-property.mlir

module {
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s4.this}> {
        talos.sv.symbol.variable @s4.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 4 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
      talos.sv.type.class_type @s5.D <{bitstream_width = 1 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "D", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s5.D>, this_variable_path = "D::this", this_variable_symbol = @s1.$root::@s2::@s5.D::@s7.this}> {
        talos.sv.symbol.class_property @s6.x <{hierarchical_name = "D::x", name = "x", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s7.this <{hierarchical_name = "D::this", is_compiler_generated, is_const, name = "this", node_id = 7 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s5.D>}> {
        }
      }
      talos.sv.symbol.variable @s8.object <{hierarchical_name = "object", lifetime = 1 : i32, name = "object", node_id = 8 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
      }
      talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> {
        talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "object", referenced_symbol = @s1.$root::@s2::@s8.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
        talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "D::x", referenced_symbol = @s1.$root::@s2::@s5.D::@s6.x, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
      }
    }
  }
}

//--- std-randomize.mlir

module {
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 3 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 4 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
      }
    }
  }
}
