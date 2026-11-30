// RUN: %split-file %s %t
// RUN: not talos-opt %t/managed.mlir '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=MANAGED
// RUN: not talos-opt %t/side-effect.mlir '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=SIDE-EFFECT

// MANAGED: error: sampled nonlocal assertion match-call arguments currently require every referenced storage leaf to have a fixed packed type
// SIDE-EFFECT: error: sampled nonlocal assertion match-call arguments must be side-effect-free value expressions

//--- managed.mlir

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 7 : i64, semantic_type = !talos.queue<!talos.integral<1, false, true, 0 : 0, logic>, 0>}> {
        }
        talos.sv.symbol.sequence @s8.s <{has_default_instance = true, hierarchical_name = "top.s", name = "s", node_id = 8 : i64, port_count = 0 : i64, port_paths = [], port_symbols = []}> {
          talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 1 : i64, local_variable_has_initializer = array<i64: 0>, local_variable_paths = ["top.s.x"], local_variable_symbols = [@s1.$root::@s3.top::@s4.top::@s8.s::@s10.x], node_id = 50 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s, semantic_type = !talos.sequence}> attributes {is_signed = false} {
            talos.sv.assertion.sequence_with_match <{has_repetition = false, match_item_count = 1 : i64, node_id = 51 : i64, repetition_is_unbounded = false}> {
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 52 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 54 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.s", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s8.s}> attributes {is_signed = false} {
                talos.sv.expression.element_select <{node_id = 55 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.q, semantic_type = !talos.queue<!talos.integral<1, false, true, 0 : 0, logic>, 0>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 57 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
          talos.sv.symbol.local_assertion_var @s10.x <{hierarchical_name = "top.s.x", name = "x", node_id = 58 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 10 : i64}> {
            talos.sv.assertion.clocking <{node_id = 11 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 12 : i64}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 14 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 1 : i64, local_variable_has_initializer = array<i64: 0>, local_variable_paths = ["top.s.x"], local_variable_symbols = [@s1.$root::@s3.top::@s4.top::@s8.s::@s10.x], node_id = 15 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s, semantic_type = !talos.sequence}> attributes {is_signed = false} {
                  talos.sv.assertion.sequence_with_match <{has_repetition = false, match_item_count = 1 : i64, node_id = 16 : i64, repetition_is_unbounded = false}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.s", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s8.s}> attributes {is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 20 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.q, semantic_type = !talos.queue<!talos.integral<1, false, true, 0 : 0, logic>, 0>}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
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
    }
  }
}

//--- side-effect.mlir

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.sequence @s7.s <{has_default_instance = true, hierarchical_name = "top.s", name = "s", node_id = 7 : i64, port_count = 0 : i64, port_paths = [], port_symbols = []}> {
          talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 1 : i64, local_variable_has_initializer = array<i64: 0>, local_variable_paths = ["top.s.x"], local_variable_symbols = [@s1.$root::@s3.top::@s4.top::@s7.s::@s9.x], node_id = 50 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.s, semantic_type = !talos.sequence}> attributes {is_signed = false} {
            talos.sv.assertion.sequence_with_match <{has_repetition = false, match_item_count = 1 : i64, node_id = 51 : i64, repetition_is_unbounded = false}> {
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 52 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 54 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.s", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s7.s}> attributes {is_signed = false} {
                talos.sv.expression.unary_op <{node_id = 55 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
          talos.sv.symbol.local_assertion_var @s9.x <{hierarchical_name = "top.s.x", name = "x", node_id = 57 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 9 : i64}> {
            talos.sv.assertion.clocking <{node_id = 10 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 11 : i64}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 13 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 1 : i64, local_variable_has_initializer = array<i64: 0>, local_variable_paths = ["top.s.x"], local_variable_symbols = [@s1.$root::@s3.top::@s4.top::@s7.s::@s9.x], node_id = 14 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.s, semantic_type = !talos.sequence}> attributes {is_signed = false} {
                  talos.sv.assertion.sequence_with_match <{has_repetition = false, match_item_count = 1 : i64, node_id = 15 : i64, repetition_is_unbounded = false}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 16 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 18 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.s", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s7.s}> attributes {is_signed = false} {
                      talos.sv.expression.unary_op <{node_id = 19 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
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
    }
  }
}
