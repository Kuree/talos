// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A return statement with a value overrides the value of the implicit variable
// of a static function, which keeps it (IEEE 1800-2023 13.4.1, 13.4.2). The
// statement stores the value if other code names the variable, as with
// `shown`, or if a later call can end without a value, as with `partial`. A
// function whose variable nobody can read, `unseen`, has no store.

// CHECK-DAG: simulation.storage.decl [[SHOWN:[0-9]+]] {{.*}}hierarchy "top.shown.shown"
// CHECK-DAG: simulation.storage.decl [[PARTIAL:[0-9]+]] {{.*}}hierarchy "top.partial.partial"

!word = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 4 : i64, semantic_type = !word}> {}
        talos.sv.symbol.subroutine @shown <{default_lifetime = 1 : i32, hierarchical_name = "top.shown", name = "shown", node_id = 23 : i64, return_variable_path = "top.shown.shown", return_variable_symbol = @root::@top::@body::@shown::@result, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 21 : i64}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.shown.x", referenced_symbol = @root::@top::@body::@shown::@x, semantic_type = !word}> {}
          }
          talos.sv.symbol.formal_argument @x <{direction = 0 : i32, hierarchical_name = "top.shown.x", lifetime = 1 : i32, name = "x", node_id = 24 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @result <{hierarchical_name = "top.shown.shown", is_compiler_generated, name = "shown", node_id = 25 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.subroutine @partial <{default_lifetime = 1 : i32, hierarchical_name = "top.partial", name = "partial", node_id = 26 : i64, return_variable_path = "top.partial.partial", return_variable_symbol = @root::@top::@body::@partial::@result, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 11 : i64}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.partial.x", referenced_symbol = @root::@top::@body::@partial::@x, semantic_type = !word}> {}
            talos.sv.statement.return <{node_id = 13 : i64}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.partial.x", referenced_symbol = @root::@top::@body::@partial::@x, semantic_type = !word}> {}
            }
          }
          talos.sv.symbol.formal_argument @x <{direction = 0 : i32, hierarchical_name = "top.partial.x", lifetime = 1 : i32, name = "x", node_id = 27 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @result <{hierarchical_name = "top.partial.partial", is_compiler_generated, name = "partial", node_id = 28 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.subroutine @unseen <{default_lifetime = 1 : i32, hierarchical_name = "top.unseen", name = "unseen", node_id = 29 : i64, return_variable_path = "top.unseen.unseen", return_variable_symbol = @root::@top::@body::@unseen::@result, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 15 : i64}> {
            talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.unseen.x", referenced_symbol = @root::@top::@body::@unseen::@x, semantic_type = !word}> {}
            talos.sv.statement.return <{node_id = 17 : i64}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.unseen.x", referenced_symbol = @root::@top::@body::@unseen::@x, semantic_type = !word}> {}
            }
            talos.sv.statement.return <{node_id = 19 : i64}> {
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.unseen.x", referenced_symbol = @root::@top::@body::@unseen::@x, semantic_type = !word}> {}
            }
          }
          talos.sv.symbol.formal_argument @x <{direction = 0 : i32, hierarchical_name = "top.unseen.x", lifetime = 1 : i32, name = "x", node_id = 30 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @result <{hierarchical_name = "top.unseen.unseen", is_compiler_generated, name = "unseen", node_id = 31 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 32 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 33 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 36 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.r", referenced_symbol = @root::@top::@body::@r, semantic_type = !word}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "shown", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 34 : i64, referenced_path = "top.shown", referenced_symbol = @root::@top::@body::@shown, semantic_type = !word, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.r", referenced_symbol = @root::@top::@body::@r, semantic_type = !word}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.r", referenced_symbol = @root::@top::@body::@r, semantic_type = !word}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "partial", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 39 : i64, referenced_path = "top.partial", referenced_symbol = @root::@top::@body::@partial, semantic_type = !word, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.r", referenced_symbol = @root::@top::@body::@r, semantic_type = !word}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.r", referenced_symbol = @root::@top::@body::@r, semantic_type = !word}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "unseen", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 44 : i64, referenced_path = "top.unseen", referenced_symbol = @root::@top::@body::@unseen, semantic_type = !word, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.r", referenced_symbol = @root::@top::@body::@r, semantic_type = !word}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.r", referenced_symbol = @root::@top::@body::@r, semantic_type = !word}> {}
                talos.sv.expression.hierarchical_value <{node_id = 49 : i64, referenced_path = "top.shown.shown", referenced_symbol = @root::@top::@body::@shown::@result, semantic_type = !word}> {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: hierarchical_name = "top.shown"
// CHECK: [[VARIABLE:%[0-9]+]] = simulation.context.storage %arg0{{\[}}[[SHOWN]]]
// CHECK-NEXT: simulation.ref.store %arg1 to [[VARIABLE]]
// CHECK-NEXT: simulation.return %arg1
// CHECK-LABEL: hierarchical_name = "top.partial"
// CHECK: [[VARIABLE:%[0-9]+]] = simulation.context.storage %arg0{{\[}}[[PARTIAL]]]
// CHECK: simulation.ref.store %arg1 to [[VARIABLE]]
// CHECK-NEXT: simulation.return %arg1
// CHECK: [[OLD:%[0-9]+]] = simulation.ref.load [[VARIABLE]]
// CHECK-NEXT: simulation.return [[OLD]]
// CHECK-LABEL: hierarchical_name = "top.unseen"
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.func private @unit_3
