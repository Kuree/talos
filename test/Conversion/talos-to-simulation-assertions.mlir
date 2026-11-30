// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=VPI
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.assertion_lowering <{definition_kind = 0 : i32, hierarchical_name = "assertion_lowering", name = "assertion_lowering", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.assertion_program <{definition_kind = 2 : i32, hierarchical_name = "assertion_program", name = "assertion_program", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> {
    }
    talos.sv.symbol.instance @s4.assertion_lowering <{hierarchical_name = "assertion_lowering", is_uninstantiated = false, name = "assertion_lowering", node_id = 4 : i64, referenced_path = "assertion_lowering", referenced_symbol = @s0.assertion_lowering}> {
      talos.sv.symbol.instance_body @s5.assertion_lowering <{hierarchical_name = "assertion_lowering", name = "assertion_lowering", node_id = 5 : i64}> {
        talos.sv.symbol.port @s6.a <{direction = 0 : i32, hierarchical_name = "assertion_lowering.a", name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.a <{hierarchical_name = "assertion_lowering.a", lifetime = 1 : i32, name = "a", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s8.b <{hierarchical_name = "assertion_lowering.b", lifetime = 1 : i32, name = "b", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "assertion_lowering", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 10 : i64}> {
            talos.sv.statement.list <{node_id = 11 : i64}> {
              talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = true, has_pass_action = true, is_deferred = false, is_final = false, node_id = 12 : i64}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "assertion_lowering.a", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s7.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "assertion_lowering.b", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s8.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                    talos.sv.expression.conversion <{node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      talos.sv.expression.conversion <{node_id = 18 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
                        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        }
                      }
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "assertion_lowering.b", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s8.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                    talos.sv.expression.conversion <{node_id = 23 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      talos.sv.expression.conversion <{node_id = 24 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
                        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        }
                      }
                    }
                  }
                }
              }
              talos.sv.statement.immediate_assertion <{assertion_kind = 1 : i32, has_fail_action = true, has_pass_action = true, is_deferred = false, is_final = false, node_id = 26 : i64}> {
                talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "assertion_lowering.a", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s7.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.statement.expression_statement <{node_id = 28 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "assertion_lowering.b", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s8.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                    talos.sv.expression.conversion <{node_id = 31 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      talos.sv.expression.conversion <{node_id = 32 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
                        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 33 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        }
                      }
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 35 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "assertion_lowering.b", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s8.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                    talos.sv.expression.conversion <{node_id = 37 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      talos.sv.expression.conversion <{node_id = 38 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
                        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        }
                      }
                    }
                  }
                }
              }
              talos.sv.statement.immediate_assertion <{assertion_kind = 2 : i32, has_fail_action = false, has_pass_action = true, is_deferred = false, is_final = false, node_id = 40 : i64}> {
                talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "assertion_lowering.a", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s7.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "assertion_lowering.b", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s8.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                    talos.sv.expression.conversion <{node_id = 45 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      talos.sv.expression.conversion <{node_id = 46 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
                        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 47 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        }
                      }
                    }
                  }
                }
              }
              talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = true, has_pass_action = true, is_deferred = true, is_final = false, node_id = 48 : i64}> {
                talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "assertion_lowering.a", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s7.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 51 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.assertion_lowering", system_scope_path = "assertion_lowering", system_scope_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering}> {
                    talos.sv.expression.string_literal <{constant_value = "pass", node_id = 52 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 53 : i64}> {
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 54 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.assertion_lowering", system_scope_path = "assertion_lowering", system_scope_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering}> {
                    talos.sv.expression.string_literal <{constant_value = "fail", node_id = 55 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                    }
                  }
                }
              }
              talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = true, is_final = false, node_id = 56 : i64}> {
                talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "assertion_lowering.a", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s7.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.statement.empty <{node_id = 58 : i64}> {
                }
              }
              talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = true, is_final = true, node_id = 59 : i64}> {
                talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "assertion_lowering.a", referenced_symbol = @s2.$root::@s4.assertion_lowering::@s5.assertion_lowering::@s7.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.statement.empty <{node_id = 61 : i64}> {
                }
              }
            }
          }
        }
      }
    }
    talos.sv.symbol.instance @s10.assertion_program <{hierarchical_name = "assertion_program", is_uninstantiated = false, name = "assertion_program", node_id = 62 : i64, referenced_path = "assertion_program", referenced_symbol = @s1.assertion_program}> {
      talos.sv.symbol.instance_body @s11.assertion_program <{hierarchical_name = "assertion_program", name = "assertion_program", node_id = 63 : i64}> {
        talos.sv.symbol.port @s12.a <{direction = 0 : i32, hierarchical_name = "assertion_program.a", name = "a", node_id = 64 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s13.a <{hierarchical_name = "assertion_program.a", lifetime = 1 : i32, name = "a", node_id = 65 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "assertion_program", node_id = 66 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = true, is_final = false, node_id = 67 : i64}> {
            talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "assertion_program.a", referenced_symbol = @s2.$root::@s10.assertion_program::@s11.assertion_program::@s13.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.statement.empty <{node_id = 69 : i64}> {
            }
          }
        }
      }
    }
  }
}

// Ordinary immediate assertions are explicit control flow.
// CHECK-DAG: cf.cond_br
// CHECK-DAG: simulation.ref.store
// CHECK-DAG: "ERROR: {{.*}}immediate assertion failed."

// Deferred expressions branch at encounter time. Every evaluation receives
// an independent report ticket that remains pending until its evaluator runs.
// CHECK-DAG: cf.cond_br
// CHECK-DAG: simulation.assert.deferred_enqueue
// CHECK-DAG: simulation.assert.deferred_mature
// CHECK-DAG: home_region = 8 : i32
// CHECK-DAG: home_region = 10 : i32
// CHECK-DAG: home_region = 16 : i32

// Both Observed/Postponed evaluators and the Reactive default action use the
// design domain, including when their enclosing procedural domain differs.
// CHECK-DAG: domain = 0 : i32
// CHECK-NOT: talos.sv.

// VPI: simulation.statement.decl [[ASSERT:[0-9]+]] in [[UNIT:[0-9]+]] scope [[SCOPE:[0-9]+]] type 665 parent
// VPI: simulation.statement.decl [[PASS:[0-9]+]] in [[UNIT]] scope [[SCOPE]] type 3 parent [[ASSERT]]
// VPI: simulation.vpi_statement_relation.decl statement [[ASSERT]] type 665 selector 104 ordinal 0 modes 1 to [[PASS]]
// VPI: simulation.statement.decl [[FAIL:[0-9]+]] in [[UNIT]] scope [[SCOPE]] type 3 parent [[ASSERT]]
// VPI: simulation.vpi_statement_relation.decl statement [[ASSERT]] type 665 selector 73 ordinal 0 modes 1 to [[FAIL]]
// VPI: simulation.statement.decl {{[0-9]+}} in [[UNIT]] scope [[SCOPE]] type 694 parent
// VPI: simulation.statement.decl {{[0-9]+}} in [[UNIT]] scope [[SCOPE]] type 695 parent
