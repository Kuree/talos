// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A random index that a constraint selects an element with is in range or chosen by
// the call. The value from before the call only counts where the call keeps it (IEEE
// 1800-2023 18.3, 18.5.12).
//
//   module top;
//     class C; rand bit [3:0] q[2]; rand int n; constraint c { q[n] == 3; } endclass
//     C c = new; int ok;
//     initial ok = c.randomize();
//   endmodule

!t0 = !talos.integral<32, true, false, 31 : 0, int>
!t1 = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!t2 = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.C <{bitstream_width = 40 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
          talos.sv.symbol.class_property @s6.q <{hierarchical_name = "top.C::q", name = "q", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !t1>}> {}
          talos.sv.symbol.class_property @s7.n <{hierarchical_name = "top.C::n", name = "n", node_id = 7 : i64, rand_mode = 1 : i32, semantic_type = !t0}> {}
          talos.sv.symbol.constraint_block @s8.c <{hierarchical_name = "top.C::c", name = "c", node_id = 8 : i64}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 9 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 10 : i64}> {
                talos.sv.expression.binary_op <{node_id = 11 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                  talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !t2}> {
                    talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !t1}> {
                      talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.C::q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s6.q, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !t1>}> {}
                      talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.C::n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s7.n, semantic_type = !t0}> {}
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !t2}> attributes {folded_constant = "32'd3", zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "3", node_id = 17 : i64, semantic_type = !t0}> {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s9.this <{hierarchical_name = "top.C::c.this", is_compiler_generated, is_const, name = "this", node_id = 18 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
          }
          talos.sv.symbol.variable @s25.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 48 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        }
        talos.sv.symbol.variable @s22.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 39 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 40 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        }
        talos.sv.symbol.variable @s23.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 41 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.procedural_block @s24 <{hierarchical_name = "top", node_id = 42 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 43 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 44 : i64, semantic_type = !t0}> {
              talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.ok, semantic_type = !t0}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 46 : i64, semantic_type = !t0, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.c, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
              }
            }
          }
        }
      }
    }
  }
}

// The first 8 bits of the assignment are q, the next 32 bits are n.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: [[MODE:%.+]] = arith.andi {{%.+}}, %c1099511627520_i64{{.*}} : i64
// CHECK-NEXT: [[ZERO:%.+]] = arith.constant {{.*}} 0 : i64
// CHECK-NEXT: [[CHOSEN:%.+]] = arith.cmpi ne, [[MODE]], [[ZERO]] : i64
// CHECK: [[LOW:%.+]] = arith.cmpi sge, [[OLD:%.+]], {{%.+}} : i65
// CHECK: [[HIGH:%.+]] = arith.cmpi sle, [[OLD]], {{%.+}} : i65
// CHECK-NEXT: [[INRANGE:%.+]] = arith.andi [[LOW]], [[HIGH]] : i1
// CHECK-NEXT: [[VALID:%.+]] = arith.ori [[CHOSEN]], [[INRANGE]] : i1
// CHECK: [[DISABLED:%.+]] = arith.cmpi ne, {{%.+}}, {{%.+}} : i64
// CHECK-NEXT: [[COUNTS:%.+]] = arith.ori [[DISABLED]], [[VALID]] : i1
// CHECK-NEXT: arith.extui [[COUNTS]] : i1 to i64
