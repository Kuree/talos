// REQUIRES: z3
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// typedef enum bit [64:0] {A1 = 1, A2 = 2} bit_e;
// typedef enum logic [129:0] {B1 = 1, B2 = 2} logic_e;
// class A; rand bit_e e; bit [64:0] want; constraint c { 65'(e) == want; } endclass
// class B; rand logic_e e; logic [129:0] want; constraint c { 130'(e) == want; } endclass
//
// IEEE 1800-2023 18.3: a candidate for a variable of an enum type with more
// than 64 bits is compared with the values of the type before it is taken.

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: cf.br ^[[TRY:bb[0-9]+]](%{{[^:]*}} : i64)
// CHECK-NEXT: ^[[TRY]](
// CHECK-NOT: cf.cond_br
// CHECK: %[[A1:.*]] = arith.cmpi eq, %[[A:.*]], %c1_i65{{.*}} : i65
// CHECK-NOT: cf.cond_br
// CHECK: %[[A2:.*]] = arith.cmpi eq, %[[A]], %c2_i65{{.*}} : i65
// CHECK-NEXT: arith.ori %[[A1]], %[[A2]] : i1
// CHECK: cf.cond_br %{{.*}}, ^bb{{[0-9]+}}(%[[A]] : i65), ^bb

// CHECK: cf.br ^[[TRY2:bb[0-9]+]](%{{[^:]*}} : i130, i64)
// CHECK-NEXT: ^[[TRY2]](
// CHECK-NOT: cf.cond_br
// CHECK: %[[B1:.*]] = arith.cmpi eq, %[[B:.*]], %c1_i130{{.*}} : i130
// CHECK-NOT: cf.cond_br
// CHECK: %[[B2:.*]] = arith.cmpi eq, %[[B]], %c2_i130{{.*}} : i130
// CHECK-NEXT: arith.ori %[[B1]], %[[B2]] : i1
// CHECK: cf.cond_br %{{.*}}, ^bb{{[0-9]+}}(%[[B]] : i130), ^bb

module attributes {coverage.language_version = 2023 : i32, talos.enum_domains = [{names = ["A1", "A2"], type = !talos.enum<"top.bit_e", !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>, values = ["65'h1", "65'h2"]}, {names = ["B1", "B2"], type = !talos.enum<"top.logic_e", !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>, values = ["130'h1", "130'h2"]}]} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s11.A <{bitstream_width = 130 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.A", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "A", node_id = 23 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s11.A>, this_variable_path = "top.A::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s11.A::@s49.this}> {
          talos.sv.symbol.class_property @s12.e <{hierarchical_name = "top.A::e", name = "e", node_id = 24 : i64, rand_mode = 1 : i32, semantic_type = !talos.enum<"top.bit_e", !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {}
          talos.sv.symbol.class_property @s13.want <{hierarchical_name = "top.A::want", name = "want", node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
          talos.sv.symbol.constraint_block @s14.c <{hierarchical_name = "top.A::c", name = "c", node_id = 26 : i64, this_variable_path = "top.A::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s11.A::@s14.c::@s15.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 27 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 28 : i64}> {
                talos.sv.expression.binary_op <{node_id = 29 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 30 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.A::e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.A::@s12.e, semantic_type = !talos.enum<"top.bit_e", !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.A::want", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.A::@s13.want, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
                }
              }
            }
            talos.sv.symbol.variable @s15.this <{hierarchical_name = "top.A::c.this", is_compiler_generated, is_const, name = "this", node_id = 33 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s11.A>}> {}
          }
          talos.sv.symbol.variable @s49.this <{hierarchical_name = "top.A::this", is_compiler_generated, is_const, name = "this", node_id = 103 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s11.A>}> {}
        }
        talos.sv.type.class_type @s28.B <{bitstream_width = 260 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 54 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s28.B>, this_variable_path = "top.B::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s28.B::@s50.this}> {
          talos.sv.symbol.class_property @s29.e <{hierarchical_name = "top.B::e", name = "e", node_id = 55 : i64, rand_mode = 1 : i32, semantic_type = !talos.enum<"top.logic_e", !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {}
          talos.sv.symbol.class_property @s30.want <{hierarchical_name = "top.B::want", name = "want", node_id = 56 : i64, semantic_type = !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
          talos.sv.symbol.constraint_block @s31.c <{hierarchical_name = "top.B::c", name = "c", node_id = 57 : i64, this_variable_path = "top.B::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s28.B::@s31.c::@s32.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 58 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 59 : i64}> {
                talos.sv.expression.binary_op <{node_id = 60 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 61 : i64, semantic_type = !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_implicit = false, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.B::e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s28.B::@s29.e, semantic_type = !talos.enum<"top.logic_e", !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.B::want", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s28.B::@s30.want, semantic_type = !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {}
                }
              }
            }
            talos.sv.symbol.variable @s32.this <{hierarchical_name = "top.B::c.this", is_compiler_generated, is_const, name = "this", node_id = 64 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s28.B>}> {}
          }
          talos.sv.symbol.variable @s50.this <{hierarchical_name = "top.B::this", is_compiler_generated, is_const, name = "this", node_id = 104 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s28.B>}> {}
        }
        talos.sv.symbol.variable @s45.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 85 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s11.A>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 86 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s11.A>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s46.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 87 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s28.B>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 88 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s28.B>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s47.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 89 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.procedural_block @s48 <{hierarchical_name = "top", node_id = 90 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 91 : i64}> {
            talos.sv.statement.list <{node_id = 92 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 93 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 94 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 95 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s47.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 96 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 97 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s45.a, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s11.A>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 98 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 99 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 100 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s47.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 101 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s46.b, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s28.B>}> attributes {is_signed = false} {}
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
