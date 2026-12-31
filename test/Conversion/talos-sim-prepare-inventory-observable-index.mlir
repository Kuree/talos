// RUN: talos-opt %s --split-input-file --talos-sim-prepare-inventory='preserve-vpi-method-bindings=false' | FileCheck %s --check-prefix=OFF
// RUN: talos-opt %s --split-input-file --talos-sim-prepare-inventory='preserve-vpi-method-bindings=true' | FileCheck %s --check-prefix=VPI

// A constant select index call still runs if its static argument, return
// variable, or local can be observed through a hierarchical name or VPI
// (IEEE 1800-2023 11.5.3, 13.4.1, 13.4.2, 37.41).

// A constant index keeps folded_constant and adds observable_index_call when
// its effects can be observed.

// OFF-LABEL: talos.sv.symbol.procedural_block @initial
// OFF: talos.sv.expression.call {{.*}}callee_name = "seen"{{.*[ {]}}folded_constant = "2", observable_index_call}
// OFF: talos.sv.expression.call {{.*}}callee_name = "hidden"{{.*[ {]}}folded_constant = "1"}
// OFF: talos.sv.expression.call {{.*}}callee_name = "auto_fn"{{.*[ {]}}folded_constant = "1"}

// VPI-LABEL: talos.sv.symbol.procedural_block @initial
// VPI: talos.sv.expression.call {{.*}}callee_name = "seen"{{.*[ {]}}folded_constant = "2", observable_index_call}
// VPI: talos.sv.expression.call {{.*}}callee_name = "hidden"{{.*[ {]}}folded_constant = "1", observable_index_call}
// VPI: talos.sv.expression.call {{.*}}callee_name = "auto_fn"{{.*[ {]}}folded_constant = "1"}

!word = !talos.integral<32, true, false, 31 : 0, int>
!arr = !talos.unpacked_array<4 x !word>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !arr}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !word}> {}
        talos.sv.symbol.subroutine @seen <{default_lifetime = 1 : i32, hierarchical_name = "top.seen", name = "seen", node_id = 6 : i64, return_variable_path = "top.seen.seen", return_variable_symbol = @root::@top::@body::@seen::@ret, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.seen.x", referenced_symbol = @root::@top::@body::@seen::@x, semantic_type = !word}> {}
          }
          talos.sv.symbol.formal_argument @x <{direction = 0 : i32, hierarchical_name = "top.seen.x", lifetime = 1 : i32, name = "x", node_id = 9 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.seen.seen", is_compiler_generated, lifetime = 1 : i32, name = "seen", node_id = 10 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.subroutine @hidden <{default_lifetime = 1 : i32, hierarchical_name = "top.hidden", name = "hidden", node_id = 11 : i64, return_variable_path = "top.hidden.hidden", return_variable_symbol = @root::@top::@body::@hidden::@ret, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 12 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !word}> {}
          }
          talos.sv.symbol.formal_argument @u <{direction = 0 : i32, hierarchical_name = "top.hidden.u", lifetime = 1 : i32, name = "u", node_id = 14 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.hidden.hidden", is_compiler_generated, lifetime = 1 : i32, name = "hidden", node_id = 15 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.subroutine @auto_fn <{default_lifetime = 0 : i32, hierarchical_name = "top.auto_fn", name = "auto_fn", node_id = 16 : i64, return_variable_path = "top.auto_fn.auto_fn", return_variable_symbol = @root::@top::@body::@auto_fn::@ret, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 17 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !word}> {}
          }
          talos.sv.symbol.formal_argument @u <{direction = 0 : i32, hierarchical_name = "top.auto_fn.u", lifetime = 0 : i32, name = "u", node_id = 19 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.auto_fn.auto_fn", is_compiler_generated, lifetime = 0 : i32, name = "auto_fn", node_id = 20 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 21 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 22 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !word}> {}
                talos.sv.expression.element_select <{node_id = 26 : i64, semantic_type = !word}> {
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !arr}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "seen", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 28 : i64, referenced_path = "top.seen", referenced_symbol = @root::@top::@body::@seen, semantic_type = !word, subroutine_kind = 0 : i32}> attributes {folded_constant = "2"} {
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !word}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !word}> {}
                talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !word}> {
                  talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !arr}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "hidden", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 35 : i64, referenced_path = "top.hidden", referenced_symbol = @root::@top::@body::@hidden, semantic_type = !word, subroutine_kind = 0 : i32}> attributes {folded_constant = "1"} {
                    talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !word}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 37 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 38 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !word}> {}
                talos.sv.expression.element_select <{node_id = 40 : i64, semantic_type = !word}> {
                  talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !arr}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "auto_fn", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 42 : i64, referenced_path = "top.auto_fn", referenced_symbol = @root::@top::@body::@auto_fn, semantic_type = !word, subroutine_kind = 0 : i32}> attributes {folded_constant = "1"} {
                    talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 43 : i64, semantic_type = !word}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !word}> {}
                talos.sv.expression.hierarchical_value <{node_id = 47 : i64, referenced_path = "top.seen.x", referenced_symbol = @root::@top::@body::@seen::@x, semantic_type = !word}> {}
              }
            }
          }
        }
      }
    }
  }
}

// -----

// Selective `$dumpvars` makes only the functions whose static variables it
// covers observable; unrelated functions still fold their constant index calls
// (IEEE 1800-2023 21.7.1.2).

// OFF-LABEL: talos.sv.symbol.procedural_block @initial
// OFF: talos.sv.expression.call {{.*}}callee_name = "dumped"{{.*[ {]}}folded_constant = "2", observable_index_call}
// OFF: talos.sv.expression.call {{.*}}callee_name = "unrelated"{{.*[ {]}}folded_constant = "1"}

// VPI-LABEL: talos.sv.symbol.procedural_block @initial
// VPI: talos.sv.expression.call {{.*}}callee_name = "dumped"{{.*[ {]}}folded_constant = "2", observable_index_call}
// VPI: talos.sv.expression.call {{.*}}callee_name = "unrelated"{{.*[ {]}}folded_constant = "1", observable_index_call}

!word = !talos.integral<32, true, false, 31 : 0, int>
!arr = !talos.unpacked_array<4 x !word>
!void = !talos.void
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !arr}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !word}> {}
        talos.sv.symbol.subroutine @dumped <{default_lifetime = 1 : i32, hierarchical_name = "top.dumped", name = "dumped", node_id = 6 : i64, return_variable_path = "top.dumped.dumped", return_variable_symbol = @root::@top::@body::@dumped::@ret, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.dumped.x", referenced_symbol = @root::@top::@body::@dumped::@x, semantic_type = !word}> {}
          }
          talos.sv.symbol.formal_argument @x <{direction = 0 : i32, hierarchical_name = "top.dumped.x", lifetime = 1 : i32, name = "x", node_id = 9 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.dumped.dumped", is_compiler_generated, lifetime = 1 : i32, name = "dumped", node_id = 10 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.subroutine @unrelated <{default_lifetime = 1 : i32, hierarchical_name = "top.unrelated", name = "unrelated", node_id = 11 : i64, return_variable_path = "top.unrelated.unrelated", return_variable_symbol = @root::@top::@body::@unrelated::@ret, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 12 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !word}> {}
          }
          talos.sv.symbol.formal_argument @u <{direction = 0 : i32, hierarchical_name = "top.unrelated.u", lifetime = 1 : i32, name = "u", node_id = 14 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.unrelated.unrelated", is_compiler_generated, lifetime = 1 : i32, name = "unrelated", node_id = 15 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 17 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
              talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$dumpvars", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, semantic_type = !void, subroutine_kind = 1 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 20 : i64, semantic_type = !word}> {}
                talos.sv.expression.arbitrary_symbol <{node_id = 21 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !void}> {}
                talos.sv.expression.arbitrary_symbol <{node_id = 22 : i64, referenced_path = "top.dumped.x", referenced_symbol = @root::@top::@body::@dumped::@x, semantic_type = !void}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !word}> {}
                talos.sv.expression.element_select <{node_id = 26 : i64, semantic_type = !word}> {
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !arr}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "dumped", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 28 : i64, referenced_path = "top.dumped", referenced_symbol = @root::@top::@body::@dumped, semantic_type = !word, subroutine_kind = 0 : i32}> attributes {folded_constant = "2"} {
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !word}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !word}> {}
                talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !word}> {
                  talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !arr}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "unrelated", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 35 : i64, referenced_path = "top.unrelated", referenced_symbol = @root::@top::@body::@unrelated, semantic_type = !word, subroutine_kind = 0 : i32}> attributes {folded_constant = "1"} {
                    talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !word}> {}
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
