// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.termination <{definition_kind = 0 : i32, hierarchical_name = "termination", name = "termination", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.termination <{hierarchical_name = "termination", is_uninstantiated = false, name = "termination", node_id = 3 : i64, referenced_path = "termination", referenced_symbol = @s0.termination}> {
      talos.sv.symbol.instance_body @s4.termination <{hierarchical_name = "termination", name = "termination", node_id = 4 : i64}> {
        talos.sv.symbol.subroutine @s5.nested_finish <{hierarchical_name = "termination.nested_finish", name = "nested_finish", node_id = 5 : i64, return_variable_path = "termination.nested_finish.nested_finish", return_variable_symbol = @s1.$root::@s3.termination::@s4.termination::@s5.nested_finish::@s6.nested_finish, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$finish", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 8 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.termination", system_scope_path = "termination.nested_finish", system_scope_symbol = @s1.$root::@s3.termination::@s4.termination::@s5.nested_finish}> {
              }
            }
            talos.sv.statement.return <{node_id = 9 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
            }
          }
          talos.sv.symbol.variable @s6.nested_finish <{hierarchical_name = "termination.nested_finish.nested_finish", is_compiler_generated, name = "nested_finish", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "termination", node_id = 12 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$finish", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 14 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.termination", system_scope_path = "termination", system_scope_symbol = @s1.$root::@s3.termination::@s4.termination}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "termination", node_id = 16 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$stop", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 18 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.termination", system_scope_path = "termination", system_scope_symbol = @s1.$root::@s3.termination::@s4.termination}> {
              talos.sv.expression.integer_literal <{constant_value = "2", node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "termination", node_id = 20 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 21 : i64}> {
            talos.sv.statement.list <{node_id = 22 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$info", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 24 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.termination", system_scope_path = "termination", system_scope_symbol = @s1.$root::@s3.termination::@s4.termination}> {
                  talos.sv.expression.string_literal <{constant_value = "info=%0d", node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$warning", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 28 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.termination", system_scope_path = "termination", system_scope_symbol = @s1.$root::@s3.termination::@s4.termination}> {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$error", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 30 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.termination", system_scope_path = "termination", system_scope_symbol = @s1.$root::@s3.termination::@s4.termination}> {
                  talos.sv.expression.string_literal <{constant_value = "continued", node_id = 31 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "termination", node_id = 32 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
            talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$fatal", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 34 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.termination", system_scope_path = "termination", system_scope_symbol = @s1.$root::@s3.termination::@s4.termination}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 35 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
              talos.sv.expression.string_literal <{constant_value = "fatal=%0d", node_id = 36 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
              }
              talos.sv.expression.integer_literal <{constant_value = "2", node_id = 37 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s11 <{block_kind = 0 : i32, hierarchical_name = "termination", node_id = 38 : i64}> {
          talos.sv.symbol.variable @s12.value <{hierarchical_name = "termination.value", lifetime = 1 : i32, name = "value", node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "termination", node_id = 40 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 41 : i64}> {
            talos.sv.statement.list <{node_id = 42 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 43 : i64, referenced_path = "termination.value", referenced_symbol = @s1.$root::@s3.termination::@s4.termination::@s11::@s12.value}> {
              }
              talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "termination.value", referenced_symbol = @s1.$root::@s3.termination::@s4.termination::@s11::@s12.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "nested_finish", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 47 : i64, referenced_path = "termination.nested_finish", referenced_symbol = @s1.$root::@s3.termination::@s4.termination::@s5.nested_finish, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 48 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$info", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 49 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.termination", system_scope_path = "termination", system_scope_symbol = @s1.$root::@s3.termination::@s4.termination::@s11}> {
                  talos.sv.expression.string_literal <{constant_value = "after=%0d", node_id = 50 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                  }
                  talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "termination.value", referenced_symbol = @s1.$root::@s3.termination::@s4.termination::@s11::@s12.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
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

// CHECK: simulation.finish
// CHECK-NEXT: simulation.return
// CHECK: simulation.stop
// CHECK-NEXT: simulation.return
// CHECK-DAG: simulation.bytes.constant "INFO: {{.*}}: termination: simulation time %0t: {{.*}}"
// CHECK-DAG: simulation.bytes.constant "WARNING: {{.*}}: termination: simulation time %0t: {{.*}}"
// CHECK-DAG: simulation.bytes.constant "ERROR: {{.*}}: termination: simulation time %0t: {{.*}}"
// CHECK: simulation.time.now
// CHECK: simulation.error
// CHECK-NEXT: simulation.display
// CHECK: simulation.bytes.constant "FATAL:
// CHECK: simulation.fatal
// CHECK-NEXT: simulation.display
// CHECK-NEXT: simulation.return
// CHECK: simulation.termination.requested
// CHECK: cf.cond_br
// CHECK-NOT: talos.sv.
