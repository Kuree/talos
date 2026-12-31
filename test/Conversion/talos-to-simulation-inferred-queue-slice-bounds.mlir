// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s

// The bounds of a queue slice can be variables. Each kind of inferred wait
// includes them (IEEE 1800-2023 7.10.1, 9.2.2.2.1, 9.4.2.2, 10.6).
//   function int f(); return q[i:j].size(); endfunction
//   always_comb n = q[i:j].size();
//   always @* m = q[i:$].size();
//   initial force e = f();
// CHECK: always_comb {top.i, top.j, top.q}
// CHECK-NEXT: @* {top.i, top.q}
// CHECK-NEXT: force {top.i, top.j, top.q}

!int = !talos.integral<32, true, false, 31 : 0, int>
!t1 = !talos.queue<!int, 0>
!t2 = !talos.subroutine<() -> !int, false>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !t1}> {}
        talos.sv.symbol.variable @s6.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 6 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s7.j <{hierarchical_name = "top.j", lifetime = 1 : i32, name = "j", node_id = 7 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s8.n <{hierarchical_name = "top.n", lifetime = 1 : i32, name = "n", node_id = 8 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s9.m <{hierarchical_name = "top.m", lifetime = 1 : i32, name = "m", node_id = 9 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s10.e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 10 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @s11.f <{hierarchical_name = "top.f", name = "f", node_id = 11 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s11.f::@s12.f, semantic_type = !t2, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 12 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 13 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top.f", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s11.f}> {
              talos.sv.expression.range_select <{node_id = 14 : i64, selection_kind = 0 : i32, semantic_type = !t1}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !t1}> {}
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.i, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.j, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.variable @s12.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 18 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 19 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.n, semantic_type = !int}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 23 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.range_select <{node_id = 24 : i64, selection_kind = 0 : i32, semantic_type = !t1}> {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !t1}> {}
                  talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.i, semantic_type = !int}> {}
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.j, semantic_type = !int}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 28 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 29 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 30 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.m", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.m, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 34 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                  talos.sv.expression.range_select <{node_id = 35 : i64, selection_kind = 0 : i32, semantic_type = !t1}> {
                    talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !t1}> {}
                    talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.i, semantic_type = !int}> {}
                    talos.sv.expression.unbounded_literal <{node_id = 38 : i64, semantic_type = !talos.unbounded}> {}
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 39 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.procedural_assign <{is_force = true, node_id = 40 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.e, semantic_type = !int}> {}
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 43 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.f, semantic_type = !int, subroutine_kind = 0 : i32}> {}
            }
          }
        }
      }
    }
  }
}
