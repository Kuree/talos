// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 11.4.11 gives `condition ? null : null` the literal-null
// type. Its enclosing assignment supplies the concrete class-handle type.

module {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s4.this}> {
        talos.sv.symbol.variable @s4.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 4 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
    }
    talos.sv.symbol.instance @s5.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 5 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s6.m <{hierarchical_name = "m", name = "m", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s7.condition <{hierarchical_name = "m.condition", lifetime = 1 : i32, name = "condition", node_id = 7 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s8.c <{hierarchical_name = "m.c", lifetime = 1 : i32, name = "c", node_id = 8 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "m", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "m.c", referenced_symbol = @s1.$root::@s5.m::@s6.m::@s8.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
              }
              talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_implicit = true} {
                talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 14 : i64, semantic_type = !talos.null}> {
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "m.condition", referenced_symbol = @s1.$root::@s5.m::@s6.m::@s7.condition, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                  }
                  talos.sv.expression.null_literal <{node_id = 16 : i64, semantic_type = !talos.null}> {
                  }
                  talos.sv.expression.null_literal <{node_id = 17 : i64, semantic_type = !talos.null}> {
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

// CHECK: %[[NULL:.*]] = simulation.class.null : !simulation.class_handle<@[[CLASS:__talos_class_[^>]+]]>
// CHECK: simulation.ref.store %[[NULL]] to %{{.*}} : !simulation.class_handle<@[[CLASS]]>
// CHECK-NOT: talos.sv.
