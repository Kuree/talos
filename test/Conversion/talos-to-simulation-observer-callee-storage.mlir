// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s


// An event expression in a task waits for all that it reads, also for a
// variable that only the called function names (IEEE 1800-2023 9.4.2).
//
//   function automatic int g(); return k; endfunction
//   task go; @(b + g()); o = 1; endtask

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-DAG: %[[B:.+]] = simulation.context.storage %arg0[0]
// CHECK-DAG: %[[K:.+]] = simulation.context.storage %arg0[1]
// CHECK: %[[OBSERVER:.+]] = simulation.observer.bind @[[EVALUATE:observer_[0-9_]+]] values(%[[B]], %[[K]],
// CHECK: simulation.suspend.observe %[[OBSERVER]], %{{.+}}, %[[B]], %[[K]],
// CHECK: simulation.func private @[[EVALUATE]](

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s6.k <{hierarchical_name = "top.k", lifetime = 1 : i32, name = "k", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s7.o <{hierarchical_name = "top.o", lifetime = 1 : i32, name = "o", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s8.g <{hierarchical_name = "top.g", name = "g", node_id = 8 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.g::@s9.g, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 9 : i64}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.k, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.variable @s9.g <{hierarchical_name = "top.g.g", is_compiler_generated, name = "g", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s10.go <{default_lifetime = 1 : i32, hierarchical_name = "top.go", name = "go", node_id = 12 : i64, semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 13 : i64}> {
            talos.sv.statement.timed <{node_id = 14 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 15 : i64}> {
                talos.sv.expression.binary_op <{node_id = 16 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 18 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.g, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.empty <{node_id = 19 : i64}> {}
            }
            talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 23 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 24 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 25 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "go", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 26 : i64, referenced_path = "top.go", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.go, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
          }
        }
      }
    }
  }
}
