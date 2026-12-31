// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// module top;
//   bit g, y;
//   class B; endclass
//   class D extends B; function void post_randomize(); g = 1; endfunction endclass
//   B b;
//   always_comb begin y = g; void'(b.randomize()); end
// endmodule
// The class of the object decides whether the call writes g (IEEE 1800-2023
// 18.6.2). So the block waits for g (9.2.2.2.1), but its own write does not
// start it again.

// CHECK: simulation.func private @{{.*}}(%{{.*}}, %[[G:[a-z0-9]+]]: !simulation.ref<i1> {{{.*}}simulation.descriptor_id = 0 : i64}
// CHECK: simulation.suspend.change %[[G]] to {{.*}} {schedule.procedural_event_wait} :

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!B = !talos.class_handle<@s1.$root::@s4.top::@s7.B>
!D = !talos.class_handle<@s1.$root::@s4.top::@s20.D>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.g <{hierarchical_name = "top.g", lifetime = 1 : i32, name = "g", node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s6.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.type.class_type @s7.B <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 7 : i64, semantic_type = !B, this_variable_path = "top.B::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s7.B::@s36.this}> {
          talos.sv.symbol.subroutine @s8.randomize <{hierarchical_name = "top.B::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 8 : i64, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 9 : i64}> {}
          }
          talos.sv.symbol.variable @s36.this <{hierarchical_name = "top.B::this", is_compiler_generated, is_const, name = "this", node_id = 66 : i64, semantic_type = !B}> {}
        }
        talos.sv.type.class_type @s20.D <{base_class = !B, bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.D", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 28 : i64, semantic_type = !D, this_variable_path = "top.D::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s20.D::@s37.this}> {
          talos.sv.source.class_extends <{base_definition = @s1.$root::@s3.top::@s4.top::@s7.B, node_id = 29 : i64}> {}
          talos.sv.symbol.subroutine @s21.post_randomize <{hierarchical_name = "top.D::post_randomize", is_pre_post_randomize, name = "post_randomize", node_id = 30 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "top.D::post_randomize.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s20.D::@s21.post_randomize::@s22.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.g, semantic_type = !bit}> attributes {is_signed = false} {}
                talos.sv.expression.conversion <{node_id = 34 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 35 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s22.this <{hierarchical_name = "top.D::post_randomize.this", is_compiler_generated, is_const, name = "this", node_id = 36 : i64, semantic_type = !D}> {}
          }
          talos.sv.symbol.subroutine @s23.randomize <{hierarchical_name = "top.D::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 37 : i64, override_path = "top.B::randomize", override_symbol = @s1.$root::@s3.top::@s4.top::@s7.B::@s8.randomize, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 38 : i64}> {}
          }
          talos.sv.symbol.variable @s37.this <{hierarchical_name = "top.D::this", is_compiler_generated, is_const, name = "this", node_id = 67 : i64, semantic_type = !D}> {}
        }
        talos.sv.symbol.variable @s34.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 55 : i64, semantic_type = !B}> {}
        talos.sv.symbol.procedural_block @s35 <{hierarchical_name = "top", node_id = 56 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 57 : i64}> {
            talos.sv.statement.list <{node_id = 58 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 59 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 60 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.y, semantic_type = !bit}> attributes {is_signed = false} {}
                  talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.g, semantic_type = !bit}> attributes {is_signed = false} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 63 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, is_void_casted, node_id = 64 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s34.b, semantic_type = !B}> attributes {is_signed = false} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
