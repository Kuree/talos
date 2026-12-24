// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --implicit-check-not=simulation.random.initialization --implicit-check-not=simulation.random.reserve_source

// h.randomize() where the design never creates an object. Nothing draws from an
// initialization RNG (IEEE 1800-2023 18.14.1), so its binding goes, and with it
// the reservation of a stream for the process, which would fail outside of one.

// CHECK-LABEL: simulation.func @__talos_root(
// CHECK: simulation.spawn @unit_0(
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.class.is_instance

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>, this_variable_path = "top.C::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s23.this}> {
          talos.sv.symbol.class_property @s6.v <{hierarchical_name = "top.C::v", name = "v", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s23.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 43 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        }
        talos.sv.symbol.variable @s19.h <{hierarchical_name = "top.h", lifetime = 1 : i32, name = "h", node_id = 27 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        talos.sv.symbol.statement_block @s20 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 28 : i64}> {
          talos.sv.symbol.variable @s21.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.procedural_block @s22 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s20, node_id = 31 : i64}> {
            talos.sv.statement.list <{node_id = 32 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 33 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20::@s21.r}> {}
              talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 35 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20::@s21.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 37 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s20}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.h", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s19.h, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 40 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s20}> {
                  talos.sv.expression.string_literal <{constant_value = "alive %0d", node_id = 41 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
                  talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20::@s21.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}

