// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// Non-ANSI split `ref static` and `const ref static` formals in functions and
// tasks (IEEE 1800-2023 13.3, 13.5.2): formal_argument carries `is_ref_static`
// and `merged_variable_symbol`, and the body begins with a matching
// variable_declaration statement.
// CHECK-LABEL: simulation.design
// CHECK-NOT: simulation.storage.decl {{.*}} "top.f.dst"
// CHECK-NOT: simulation.storage.decl {{.*}} "top.t.dst"
// CHECK: simulation.func private @unit_0({{.*}}!simulation.argument_ref<i32>{{.*}})
// CHECK: simulation.func private @unit_1({{.*}}!simulation.ref<i32>{{.*}})
// CHECK: simulation.func private @unit_2({{.*}}!simulation.argument_ref<i32>{{.*}})

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.gx <{hierarchical_name = "top.gx", lifetime = 1 : i32, name = "gx", node_id = 5 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @s6.f <{hierarchical_name = "top.f", name = "f", node_id = 6 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 7 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 8 : i64, referenced_path = "top.f.dst", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.dst}> {}
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.f.dst", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.dst, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s7.dst <{direction = 3 : i32, hierarchical_name = "top.f.dst", is_ref_static, merged_variable_path = "top.f.dst", merged_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.dst, name = "dst", node_id = 13 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s8.dst <{hierarchical_name = "top.f.dst", name = "dst", node_id = 14 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s9.t <{hierarchical_name = "top.t", name = "t", node_id = 15 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 16 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 17 : i64, referenced_path = "top.t.dst", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.t::@s11.dst}> {}
            talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.t.dst", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.t::@s11.dst, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s10.dst <{direction = 3 : i32, hierarchical_name = "top.t.dst", is_ref_static, merged_variable_path = "top.t.dst", merged_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.t::@s11.dst, name = "dst", node_id = 22 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s11.dst <{hierarchical_name = "top.t.dst", name = "dst", node_id = 23 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s12.g <{hierarchical_name = "top.g", name = "g", node_id = 24 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s12.g::@s15.g, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 25 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 26 : i64, referenced_path = "top.g.src", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.g::@s14.src}> {}
            talos.sv.statement.return <{node_id = 27 : i64}> {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.g.src", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.g::@s14.src, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s13.src <{direction = 3 : i32, hierarchical_name = "top.g.src", is_const, is_ref_static, merged_variable_path = "top.g.src", merged_variable_symbol = @s1.$root::@s3.top::@s4.top::@s12.g::@s14.src, name = "src", node_id = 29 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s14.src <{hierarchical_name = "top.g.src", name = "src", node_id = 30 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s15.g <{hierarchical_name = "top.g.g", is_compiler_generated, name = "g", node_id = 31 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 32 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 33 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 35 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.gx", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.gx, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 37 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "t", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 38 : i64, referenced_path = "top.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.gx", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.gx, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 40 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.gx", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.gx, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 43 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.g, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.gx", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.gx, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
