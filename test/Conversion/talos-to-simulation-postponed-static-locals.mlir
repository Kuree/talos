// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 --split-input-file --verify-diagnostics -o /dev/null

// A static local variable declared in a function cannot be written from
// $strobe, even when the function itself is static (IEEE 1800-2023 4.4.2.9,
// 6.21, 13.4.2).

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @s5.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 5 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.f::@s6.f, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 7 : i64, referenced_path = "top.f.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f::@s7.n}> {}
            talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
              // expected-note @below {{it happens here}}
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.f.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f::@s7.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.return <{node_id = 12 : i64}> {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.f.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f::@s7.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.variable @s6.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s7.n <{hierarchical_name = "top.f.n", lifetime = 1 : i32, name = "n", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 17 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$strobe", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "%0d", node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
                // expected-error @below {{this changes 'top.f.n', which is not allowed in the Postponed region}}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 21 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {}
              }
            }
          }
        }
      }
    }
  }
}

// -----

// A static local variable in an automatic function is refused too.

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @s5.fa <{hierarchical_name = "top.fa", name = "fa", node_id = 5 : i64, return_variable_path = "top.fa.fa", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.fa::@s6.fa, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 7 : i64, referenced_path = "top.fa.sa", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.fa::@s7.sa}> {}
            talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
              // expected-note @below {{it happens here}}
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.fa.sa", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.fa::@s7.sa, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.return <{node_id = 12 : i64}> {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.fa.sa", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.fa::@s7.sa, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.variable @s6.fa <{hierarchical_name = "top.fa.fa", is_compiler_generated, name = "fa", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s7.sa <{hierarchical_name = "top.fa.sa", lifetime = 1 : i32, name = "sa", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 17 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$strobe", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "%0d", node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
                // expected-error @below {{this changes 'top.fa.sa', which is not allowed in the Postponed region}}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "fa", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 21 : i64, referenced_path = "top.fa", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.fa, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {}
              }
            }
          }
        }
      }
    }
  }
}

// -----

// A static function's formal arguments, implicit return variable, and
// automatic local variables stay allowed in $strobe (IEEE 1800-2023 4.4.2.9,
// 13.4.1, 13.4.2).

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s6.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 6 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 7 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 8 : i64, referenced_path = "top.f.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s9.t}> {}
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.f.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s9.t, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.f.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.f.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.f.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s9.t, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s7.x <{direction = 0 : i32, hierarchical_name = "top.f.x", lifetime = 1 : i32, name = "x", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s8.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s9.t <{hierarchical_name = "top.f.t", name = "t", node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 21 : i64}> {
            talos.sv.statement.list <{node_id = 22 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.hierarchical_value <{node_id = 26 : i64, referenced_path = "top.f.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$strobe", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 28 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                  talos.sv.expression.string_literal <{constant_value = "%0d", node_id = 29 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 30 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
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
