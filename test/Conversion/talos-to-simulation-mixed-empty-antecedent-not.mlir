// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --implicit-check-not='$concurrent_revoke'
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3 observed-kernels=false' | FileCheck %s --implicit-check-not='$concurrent_revoke'
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' --emit-bytecode -o /dev/null
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.port @s5.clk <{direction = 0 : i32, hierarchical_name = "top.clk", name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s7.a <{direction = 0 : i32, hierarchical_name = "top.a", name = "a", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s8.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s9.b <{direction = 0 : i32, hierarchical_name = "top.b", name = "b", node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s10.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s11.c <{direction = 0 : i32, hierarchical_name = "top.c", name = "c", node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s12.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s13.d <{direction = 0 : i32, hierarchical_name = "top.d", name = "d", node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s14.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s15.dis <{direction = 0 : i32, hierarchical_name = "top.dis", name = "dis", node_id = 15 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s16.dis <{hierarchical_name = "top.dis", lifetime = 1 : i32, name = "dis", node_id = 16 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.statement_block @s17.a0 <{block_kind = 0 : i32, hierarchical_name = "top.a0", name = "a0", node_id = 17 : i64}> {
        }
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top", node_id = 18 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.a0", block_symbol = @s1.$root::@s3.top::@s4.top::@s17.a0, node_id = 19 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 20 : i64}> {
              talos.sv.assertion.clocking <{node_id = 21 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 22 : i64}> {
                  talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.unary <{has_range = false, node_id = 24 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                  talos.sv.assertion.binary <{node_id = 25 : i64, operator_kind = 12 : i32}> {
                    talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 26 : i64, repetition_is_unbounded = false, repetition_kind = 0 : i32, repetition_max = 1 : i64, repetition_min = 0 : i64}> {
                      talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 28 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 31 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.a0", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s17.a0}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "impl-pass", node_id = 32 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 34 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.a0", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s17.a0}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "impl-fail", node_id = 35 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s19.a1 <{block_kind = 0 : i32, hierarchical_name = "top.a1", name = "a1", node_id = 36 : i64}> {
        }
        talos.sv.symbol.procedural_block @s20 <{hierarchical_name = "top", node_id = 37 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.a1", block_symbol = @s1.$root::@s3.top::@s4.top::@s19.a1, node_id = 38 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 39 : i64}> {
              talos.sv.assertion.clocking <{node_id = 40 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 41 : i64}> {
                  talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.unary <{has_range = false, node_id = 43 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                  talos.sv.assertion.binary <{node_id = 44 : i64, operator_kind = 14 : i32}> {
                    talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 45 : i64, repetition_is_unbounded = false, repetition_kind = 0 : i32, repetition_max = 1 : i64, repetition_min = 0 : i64}> {
                      talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 47 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 49 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 50 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.a1", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s19.a1}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "follow-pass", node_id = 51 : i64, semantic_type = !talos.ranged_packed_array<87 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 52 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 53 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.a1", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s19.a1}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "follow-fail", node_id = 54 : i64, semantic_type = !talos.ranged_packed_array<87 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s21.a2 <{block_kind = 0 : i32, hierarchical_name = "top.a2", name = "a2", node_id = 55 : i64}> {
        }
        talos.sv.symbol.procedural_block @s22 <{hierarchical_name = "top", node_id = 56 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.a2", block_symbol = @s1.$root::@s3.top::@s4.top::@s21.a2, node_id = 57 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 58 : i64}> {
              talos.sv.assertion.clocking <{node_id = 59 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 60 : i64}> {
                  talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.unary <{has_range = false, node_id = 62 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                  talos.sv.assertion.binary <{node_id = 63 : i64, operator_kind = 14 : i32}> {
                    talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 64 : i64, repetition_is_unbounded = false, repetition_kind = 0 : i32, repetition_max = 1 : i64, repetition_min = 0 : i64}> {
                      talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 66 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 68 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 69 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.a2", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s21.a2}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "cover-hit", node_id = 70 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s23.a3 <{block_kind = 0 : i32, hierarchical_name = "top.a3", name = "a3", node_id = 71 : i64}> {
        }
        talos.sv.symbol.procedural_block @s24 <{hierarchical_name = "top", node_id = 72 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.a3", block_symbol = @s1.$root::@s3.top::@s4.top::@s23.a3, node_id = 73 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 74 : i64}> {
              talos.sv.assertion.clocking <{node_id = 75 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 76 : i64}> {
                  talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.disable_iff <{node_id = 78 : i64}> {
                  talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.dis", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16.dis, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.assertion.unary <{has_range = false, node_id = 80 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                    talos.sv.assertion.binary <{node_id = 81 : i64, operator_kind = 12 : i32}> {
                      talos.sv.assertion.binary <{node_id = 82 : i64, operator_kind = 1 : i32}> {
                        talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 83 : i64, repetition_is_unbounded = false, repetition_kind = 0 : i32, repetition_max = 0 : i64, repetition_min = 0 : i64}> {
                          talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                          }
                        }
                        talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 85 : i64}> {
                          talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 86 : i64, repetition_is_unbounded = false}> {
                            talos.sv.expression.named_value <{node_id = 87 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                            }
                          }
                          talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 88 : i64, repetition_is_unbounded = false}> {
                            talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                            }
                          }
                        }
                      }
                      talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 90 : i64}> {
                        talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 91 : i64, repetition_is_unbounded = false}> {
                          talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                          }
                        }
                        talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 93 : i64, repetition_is_unbounded = false}> {
                          talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.d, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                          }
                        }
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 95 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 96 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.a3", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s23.a3}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "long-pass", node_id = 97 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 98 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 99 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.a3", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s23.a3}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "long-fail", node_id = 100 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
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

// Temporal negation retains the mixed current/handoff source-age coalescer.
// Live implication failure selects the outer pass action and live implication
// success selects the outer fail action. A weak pending implication succeeds
// at EOS, so its negation emits only the outer failure callback.
// CHECK-NOT: @unit_0.$concurrent_eos_branch_report.20.pass
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_eos_branch_report.20.fail
// CHECK: simulation.bytes.constant "impl-fail"
// CHECK-NOT: @unit_0.$concurrent_eos_branch_report.20.pass
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_eos_branch.20
// CHECK: simulation.branching_antecedent_eos_result = "fail"
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.branching_antecedent_consequent_eos_strength = "weak"
// CHECK-SAME: simulation.branching_antecedent_result_horizon = 2 : i64
// CHECK-SAME: simulation.mixed_empty_antecedent_current_tick_channels = 1 : i64
// CHECK-SAME: simulation.mixed_empty_antecedent_handoff_channels = 1 : i64
// CHECK-SAME: simulation.mixed_empty_antecedent_nonoverlap
// CHECK-SAME: simulation.temporal_property_negation
// CHECK: simulation.branching_antecedent_universal_failure
// CHECK: simulation.branching_antecedent_universal_success
// CHECK: simulation.spawn @unit_0.fork.20.0.0
// CHECK: simulation.spawn @unit_0.fork.20.1.1
// CHECK: simulation.spawn @unit_0.fork.20.0.0
// CHECK: simulation.spawn @unit_0.fork.20.1.1
// CHECK-NOT: simulation.spawn @unit_0.fork.20

// Followed-by retains its existential result before the one final property
// inversion. A handoff that is left at the end has no next clock, so the
// followed-by has failed (F.3.4.3.6) and the outer negation passes.
// CHECK-NOT: @unit_1.$concurrent_eos_branch_report.39.fail
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_eos_branch_report.39.pass
// CHECK: simulation.bytes.constant "follow-pass"
// CHECK-NOT: @unit_1.$concurrent_eos_branch_report.39.fail
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_eos_branch.39
// CHECK: simulation.branching_antecedent_eos_result = "pass"
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.branching_antecedent_consequent_eos_strength = "weak"
// CHECK-SAME: simulation.followed_by_monitor
// CHECK-SAME: simulation.mixed_empty_antecedent_nonoverlap
// CHECK-SAME: simulation.temporal_property_negation
// CHECK: simulation.branching_antecedent_existential_success
// CHECK: simulation.branching_antecedent_existential_failure
// CHECK: simulation.spawn @unit_1.fork.39.0.0
// CHECK: simulation.spawn @unit_1.fork.39.1.1
// CHECK: simulation.spawn @unit_1.fork.39.0.0
// CHECK: simulation.spawn @unit_1.fork.39.1.1
// CHECK-NOT: simulation.spawn @unit_1.fork.39

// Cover-property gives the operand a strong pending completion. Negation
// turns that failure into the one observable cover pass, including at EOS.
// CHECK-NOT: @unit_2.$concurrent_eos_branch_report.58.fail
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_eos_branch_report.58.pass
// CHECK: simulation.bytes.constant "cover-hit"
// CHECK-NOT: @unit_2.$concurrent_eos_branch_report.58.fail
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_eos_branch.58
// CHECK: simulation.branching_antecedent_eos_result = "pass"
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: simulation.branching_antecedent_consequent_eos_strength = "strong"
// CHECK-SAME: simulation.followed_by_monitor
// CHECK-SAME: simulation.mixed_empty_antecedent_nonoverlap
// CHECK-SAME: simulation.temporal_property_negation
// CHECK: simulation.branching_antecedent_existential_failure
// CHECK: simulation.spawn @unit_2.fork.58.0.0
// CHECK: simulation.spawn @unit_2.fork.58.0.0
// CHECK-NOT: simulation.spawn @unit_2.fork.58.0.0

// A multi-age mixed antecedent and multi-age consequent retain every state
// cell under disable. EOS selects only the negated weak failure action. A
// disable after an attempt ended does not cancel it (IEEE 1800-2023 16.12), so
// the queued report has no disable guard.
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_cancel.74
// CHECK-COUNT-4: simulation.ref.store {{.*}} : i64, !simulation.ref<i64>
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: arith.addi
// CHECK-NOT: @unit_3.$concurrent_eos_branch_report.74.pass
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_eos_branch_report.74.fail
// CHECK-NOT: arith.cmpi
// CHECK: simulation.return
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_eos_branch.74
// CHECK: simulation.branching_antecedent_eos_result = "fail"
// CHECK: simulation.branching_antecedent_eos_source_age = 3 : i64
// CHECK: simulation.branching_antecedent_eos_source_age = 2 : i64
// CHECK: simulation.branching_antecedent_eos_source_age = 1 : i64
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: simulation.branching_antecedent_result_horizon = 4 : i64
// CHECK-SAME: simulation.mixed_empty_antecedent_current_tick_channels = 1 : i64
// CHECK-SAME: simulation.mixed_empty_antecedent_handoff_channels = 1 : i64
// CHECK-SAME: simulation.mixed_empty_antecedent_nonoverlap
// CHECK-SAME: simulation.temporal_property_negation
