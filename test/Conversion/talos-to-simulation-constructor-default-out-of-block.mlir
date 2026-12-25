// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// class B; int n; extern function new(int x = 1); endclass
// function B::new(int x); n = x; endfunction
// class D extends B(default); endclass
// module top; D d; initial d = new(17); endmodule
// `default` stands for the arguments of the constructor of B, whose body is
// outside of the class, and the constructor of D passes them on (IEEE
// 1800-2023 8.17, 8.24).
//
// The unused built-in randomization methods are omitted from the input below.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[THIS:[^ :]+]]: !simulation.class_handle<@__talos_class_s{{[0-9]+}}_D>
// CHECK-SAME: %[[X:[^ :]+]]: i32
// CHECK: %[[BASE:.+]] = simulation.class.cast %[[THIS]]
// CHECK: simulation.class.direct_call @unit_0 %[[BASE]](%[[X]])

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.class_type @s3.B <{bitstream_width = 32 : i64, constructor_path = "B::new", constructor_symbol = @s1.$root::@s2::@s3.B::@s5.new::@s7.new, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.B>, this_variable_path = "B::this", this_variable_symbol = @s1.$root::@s2::@s3.B::@s42.this}> {
        talos.sv.symbol.class_property @s4.n <{hierarchical_name = "B::n", name = "n", node_id = 4 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.method_prototype @s5.new <{extern_implementation_count = 0 : i64, extern_implementation_paths = [], extern_implementation_symbols = [], hierarchical_name = "B::new", is_constructor, name = "new", node_id = 5 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32, subroutine_path = "B::new", subroutine_symbol = @s1.$root::@s2::@s3.B::@s5.new::@s7.new}> {
          talos.sv.symbol.formal_argument @s6.x <{direction = 0 : i32, hierarchical_name = "B::new.x", name = "x", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.subroutine @s7.new <{hierarchical_name = "B::new", is_constructor, name = "new", node_id = 8 : i64, out_of_block_index = 2 : i64, prototype_path = "B::new", prototype_symbol = @s1.$root::@s2::@s3.B::@s5.new, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "B::new.this", this_variable_symbol = @s1.$root::@s2::@s3.B::@s5.new::@s7.new::@s9.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "B::n", referenced_symbol = @s1.$root::@s2::@s3.B::@s4.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "B::new.x", referenced_symbol = @s1.$root::@s2::@s3.B::@s5.new::@s7.new::@s8.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.symbol.formal_argument @s8.x <{direction = 0 : i32, hierarchical_name = "B::new.x", name = "x", node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
            talos.sv.symbol.variable @s9.this <{hierarchical_name = "B::new.this", is_compiler_generated, is_const, name = "this", node_id = 15 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.B>}> {}
          }
        }
        talos.sv.symbol.variable @s42.this <{hierarchical_name = "B::this", is_compiler_generated, is_const, name = "this", node_id = 73 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.B>}> {}
      }
      talos.sv.type.class_type @s22.D <{base_class = !talos.class_handle<@s1.$root::@s2::@s3.B>, bitstream_width = 32 : i64, constructor_path = "D::new", constructor_symbol = @s1.$root::@s2::@s22.D::@s36.new, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "D", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 36 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s22.D>, this_variable_path = "D::this", this_variable_symbol = @s1.$root::@s2::@s22.D::@s43.this}> {
        talos.sv.source.class_extends <{base_definition = @s1.$root::@s2::@s3.B, constructor_arguments = "(default)", node_id = 37 : i64}> {}
        talos.sv.symbol.transparent_member @s23.n <{hierarchical_name = "D::n", name = "n", node_id = 38 : i64}> {}
        talos.sv.symbol.subroutine @s36.new <{has_defaulted_super_arg, hierarchical_name = "D::new", is_builtin, is_constructor, name = "new", node_id = 59 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 60 : i64}> {}
          talos.sv.symbol.formal_argument @s37.x <{direction = 0 : i32, hierarchical_name = "D::new.x", name = "x", node_id = 61 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 62 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
        }
        talos.sv.symbol.variable @s43.this <{hierarchical_name = "D::this", is_compiler_generated, is_const, name = "this", node_id = 74 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s22.D>}> {}
      }
    }
    talos.sv.symbol.instance @s38.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 63 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s39.top <{hierarchical_name = "top", name = "top", node_id = 64 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s40.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 65 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s22.D>}> {}
        talos.sv.symbol.procedural_block @s41 <{hierarchical_name = "top", node_id = 66 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 67 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 68 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s22.D>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s38.top::@s39.top::@s40.d, semantic_type = !talos.class_handle<@s1.$root::@s2::@s22.D>}> attributes {is_signed = false} {}
              talos.sv.expression.new_class <{is_super_class = false, node_id = 70 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s22.D>}> attributes {is_signed = false} {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "new", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 71 : i64, referenced_path = "D::new", referenced_symbol = @s1.$root::@s2::@s22.D::@s36.new, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.integer_literal <{constant_value = "17", is_declared_unsized = true, node_id = 72 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}

