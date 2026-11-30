// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s5.this}> {
        talos.sv.symbol.class_property @s4.data <{hierarchical_name = "C::data", name = "data", node_id = 4 : i64, rand_mode = 1 : i32, semantic_type = !talos.dynarray<!talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {
        }
        talos.sv.symbol.class_property @s13.items <{hierarchical_name = "C::items", name = "items", node_id = 13 : i64, rand_mode = 1 : i32, semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>}> {
        }
        talos.sv.symbol.constraint_block @s14.sized <{hierarchical_name = "C::sized", name = "sized", node_id = 14 : i64, this_variable_path = "C::sized.this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s14.sized::@s20.constraint_this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 15 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 16 : i64}> {
              talos.sv.expression.binary_op <{node_id = 17 : i64, operator_kind = 19 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.binary_op <{node_id = 18 : i64, operator_kind = 14 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "C::data", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.data, semantic_type = !talos.dynarray<!talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.expression.binary_op <{node_id = 22 : i64, operator_kind = 16 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 23 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "C::data", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.data, semantic_type = !talos.dynarray<!talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1000", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
          talos.sv.symbol.variable @s20.constraint_this <{hierarchical_name = "C::sized.this", is_compiler_generated, is_const, name = "this", node_id = 26 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          }
        }
        talos.sv.symbol.variable @s5.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
    }
    talos.sv.symbol.instance @s6.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 6 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s7.top <{hierarchical_name = "top", name = "top", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s8.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 8 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s6.top::@s7.top}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s8.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

// A hard size constraint participates in the same aggregate solve. The
// accepted size creates the replacement array before its elements are
// randomized. The unconstrained queue retains its size and is not recreated.
// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[ARRAY:.*]] = simulation.managed.load {{.*}} -> !simulation.dynamic_array<!simulation.packed_array<7 : 0 x i1>>
// CHECK: %[[OLD_SIZE:.*]] = simulation.container.size %[[ARRAY]]
// CHECK: arith.cmpi sgt, {{.*}}, {{.*}} : i32
// CHECK: arith.cmpi slt, {{.*}}, {{.*}} : i32
// CHECK: simulation.managed.load {{.*}} -> !simulation.dynamic_array<!simulation.packed_array<7 : 0 x i1>>
// CHECK: ^{{bb[0-9]+}}(%[[RESIZE_SOURCE:[0-9]+]]: !simulation.dynamic_array<!simulation.packed_array<7 : 0 x i1>>):
// CHECK: %[[RESIZED:.*]] = simulation.container.create_like %[[RESIZE_SOURCE]], %[[RESIZE_SOURCE]],
// CHECK: simulation.managed.store %[[RESIZED]]
// CHECK: %[[NEW_ARRAY:.*]] = simulation.managed.load {{.*}} -> !simulation.dynamic_array<!simulation.packed_array<7 : 0 x i1>>
// CHECK: %[[SIZE:.*]] = simulation.container.size %[[NEW_ARRAY]]
// CHECK: cf.br ^[[HEADER:bb[0-9]+]](
// CHECK: ^[[HEADER]](%[[INDEX:.*]]: i64, %[[STATE:.*]]: i64):
// CHECK: arith.cmpi ult, %[[INDEX]], %[[SIZE]]
// CHECK: simulation.container.write %[[NEW_ARRAY]], %[[INDEX]],
// CHECK: %[[QUEUE:.*]] = simulation.managed.load {{.*}} -> !simulation.queue<i32, 0>
// CHECK: %[[QUEUE_SIZE:.*]] = simulation.container.size %[[QUEUE]]
// CHECK: arith.cmpi ult, {{.*}}, %[[QUEUE_SIZE]]
// CHECK: simulation.container.write %[[QUEUE]],
// CHECK-NOT: simulation.container.create_like %[[QUEUE]]
