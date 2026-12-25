// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The size of a random queue that $size returns is the size that the solver
// chooses, also in the arithmetic of an index (IEEE 1800-2023 18.4, 20.7).
//
//   module top;
//     class C; rand bit [3:0] q[$]; constraint c { q.size() < 3; q[$size(q)-1] == 9; } endclass
//     C c = new; int ok;
//     initial ok = c.randomize();
//   endmodule

!t0 = !talos.integral<32, true, false, 31 : 0, int>
!t1 = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!t2 = !talos.integral<32, true, true, 31 : 0, integer>
!t3 = !talos.integral<1, false, false, 0 : 0, bit>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
          talos.sv.symbol.class_property @s6.q <{hierarchical_name = "top.C::q", name = "q", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !talos.queue<!t1, 0>}> {}
          talos.sv.symbol.constraint_block @s7.c <{hierarchical_name = "top.C::c", name = "c", node_id = 7 : i64}> {
            talos.sv.constraint.list <{item_count = 2 : i64, node_id = 8 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 9 : i64}> {
                talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 16 : i32, semantic_type = !t3}> attributes {is_signed = false} {
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 11 : i64, semantic_type = !t0, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.C::q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s6.q, semantic_type = !talos.queue<!t1, 0>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "3", node_id = 13 : i64, semantic_type = !t0}> attributes {is_signed = true} {}
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 14 : i64}> {
                talos.sv.expression.binary_op <{node_id = 15 : i64, operator_kind = 9 : i32, semantic_type = !t3}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !t3>}> attributes {is_signed = false} {
                    talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !t1}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.C::q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s6.q, semantic_type = !talos.queue<!t1, 0>}> attributes {is_signed = false} {}
                      talos.sv.expression.binary_op <{node_id = 19 : i64, operator_kind = 1 : i32, semantic_type = !t2}> attributes {is_signed = true} {
                        talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$size", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 20 : i64, semantic_type = !t2, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                          talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.C::q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s6.q, semantic_type = !talos.queue<!t1, 0>}> attributes {is_signed = false} {}
                        }
                        talos.sv.expression.conversion <{node_id = 22 : i64, semantic_type = !t2}> attributes {folded_constant = "1", is_signed = true} {
                          talos.sv.expression.integer_literal <{constant_value = "1", node_id = 23 : i64, semantic_type = !t0}> attributes {is_signed = true} {}
                        }
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 24 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !t3>}> attributes {folded_constant = "32'd9", is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "9", node_id = 25 : i64, semantic_type = !t0}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s8.this <{hierarchical_name = "top.C::c.this", is_compiler_generated, is_const, name = "this", node_id = 26 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
          }
          talos.sv.symbol.variable @s24.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 56 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        }
        talos.sv.symbol.variable @s21.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 47 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 48 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s22.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 49 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.procedural_block @s23 <{hierarchical_name = "top", node_id = 50 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 52 : i64, semantic_type = !t0}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.ok, semantic_type = !t0}> attributes {is_signed = true} {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 54 : i64, semantic_type = !t0, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21.c, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> attributes {is_signed = false} {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.aggregate.import_bitstream
// CHECK: arith.cmpi slt, [[SIZE:%.+]], {{%.+}} : i32
// CHECK: [[INDEX:%.+]] = arith.subi [[SIZE]], {{%.+}} : i32
// CHECK-NEXT: [[EXISTS:%.+]] = arith.cmpi ult, [[INDEX]], [[SIZE]] : i32
// CHECK: [[NINE:%.+]] = arith.cmpi eq, {{%.+}}, {{%.+}} : i32
// CHECK-NEXT: arith.andi [[EXISTS]], [[NINE]] : i1
