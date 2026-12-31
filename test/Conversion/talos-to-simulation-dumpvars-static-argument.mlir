// RUN: talos-opt %s --split-input-file --talos-sim-prepare='preserve-vpi-method-bindings=false' | FileCheck %s

// Static formal arguments covered by `$dumpvars` receive storage bindings even
// without VPI, while static arguments outside a selective dump stay unstored
// (IEEE 1800-2023 13.4.2, 21.7.1.2).

// CHECK-LABEL: simulation.design
// CHECK-NOT: hierarchy "top.g.u" {{.*}}simulation.unstored_variable
// CHECK-NOT: hierarchy "p::f.x" {{.*}}simulation.unstored_variable
// CHECK: simulation.func private @{{.*}}g{{.*}}#simulation.descriptor_binding<path = "top.g.u"

!word = !talos.integral<32, true, false, 31 : 0, int>
!void = !talos.void
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.package @p <{hierarchical_name = "p", name = "p", node_id = 2 : i64}> {
      talos.sv.symbol.subroutine @f <{default_lifetime = 1 : i32, hierarchical_name = "p::f", name = "f", node_id = 3 : i64, return_variable_path = "p::f.f", return_variable_symbol = @root::@p::@f::@ret, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
        talos.sv.statement.return <{node_id = 4 : i64}> {
          talos.sv.expression.integer_literal <{constant_value = "9", is_declared_unsized = true, node_id = 5 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.formal_argument @x <{direction = 0 : i32, hierarchical_name = "p::f.x", lifetime = 1 : i32, name = "x", node_id = 6 : i64, semantic_type = !word}> {}
        talos.sv.symbol.variable @ret <{hierarchical_name = "p::f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 7 : i64, semantic_type = !word}> {}
      }
    }
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 8 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 9 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 10 : i64, semantic_type = !word}> {}
        talos.sv.symbol.subroutine @g <{default_lifetime = 1 : i32, hierarchical_name = "top.g", name = "g", node_id = 11 : i64, return_variable_path = "top.g.g", return_variable_symbol = @root::@top::@body::@g::@ret, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 12 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !word}> {}
          }
          talos.sv.symbol.formal_argument @u <{direction = 0 : i32, hierarchical_name = "top.g.u", lifetime = 1 : i32, name = "u", node_id = 14 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.g.g", is_compiler_generated, lifetime = 1 : i32, name = "g", node_id = 15 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 17 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$dumpvars", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, semantic_type = !void, subroutine_kind = 1 : i32}> {}
            }
            talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !word}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 23 : i64, referenced_path = "p::f", referenced_symbol = @root::@p::@f, semantic_type = !word, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.integer_literal <{constant_value = "13", is_declared_unsized = true, node_id = 24 : i64, semantic_type = !word}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 25 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 26 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !word}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 28 : i64, referenced_path = "top.g", referenced_symbol = @root::@top::@body::@g, semantic_type = !word, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !word}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// -----

// CHECK-LABEL: simulation.design
// CHECK-NOT: hierarchy "top.dumped.x" {{.*}}simulation.unstored_variable
// CHECK: simulation.storage.decl {{.*}} hierarchy "top.unrelated.u" {{.*}}simulation.unstored_variable

!word = !talos.integral<32, true, false, 31 : 0, int>
!void = !talos.void
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 4 : i64, semantic_type = !word}> {}
        talos.sv.symbol.subroutine @dumped <{default_lifetime = 1 : i32, hierarchical_name = "top.dumped", name = "dumped", node_id = 5 : i64, return_variable_path = "top.dumped.dumped", return_variable_symbol = @root::@top::@body::@dumped::@ret, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 6 : i64}> {
            talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "top.dumped.x", referenced_symbol = @root::@top::@body::@dumped::@x, semantic_type = !word}> {}
          }
          talos.sv.symbol.formal_argument @x <{direction = 0 : i32, hierarchical_name = "top.dumped.x", lifetime = 1 : i32, name = "x", node_id = 8 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.dumped.dumped", is_compiler_generated, lifetime = 1 : i32, name = "dumped", node_id = 9 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.subroutine @unrelated <{default_lifetime = 1 : i32, hierarchical_name = "top.unrelated", name = "unrelated", node_id = 10 : i64, return_variable_path = "top.unrelated.unrelated", return_variable_symbol = @root::@top::@body::@unrelated::@ret, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 11 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !word}> {}
          }
          talos.sv.symbol.formal_argument @u <{direction = 0 : i32, hierarchical_name = "top.unrelated.u", lifetime = 1 : i32, name = "u", node_id = 13 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.unrelated.unrelated", is_compiler_generated, lifetime = 1 : i32, name = "unrelated", node_id = 14 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 16 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
              talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$dumpvars", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 18 : i64, semantic_type = !void, subroutine_kind = 1 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !word}> {}
                talos.sv.expression.arbitrary_symbol <{node_id = 20 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !void}> {}
                talos.sv.expression.arbitrary_symbol <{node_id = 21 : i64, referenced_path = "top.dumped.x", referenced_symbol = @root::@top::@body::@dumped::@x, semantic_type = !void}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !word}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "dumped", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 25 : i64, referenced_path = "top.dumped", referenced_symbol = @root::@top::@body::@dumped, semantic_type = !word, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !word}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !word}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "unrelated", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 30 : i64, referenced_path = "top.unrelated", referenced_symbol = @root::@top::@body::@unrelated, semantic_type = !word, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 31 : i64, semantic_type = !word}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
