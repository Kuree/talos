// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' -o %t.threaded
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' --mlir-disable-threading -o %t.serial
// RUN: diff %t.threaded %t.serial

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }

        // A sequence property is weak in an assertion. Negation switches the
        // outer property to strong, so each pending attempt fails at EOS.
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 11 : i64}> {
            talos.sv.assertion.clocking <{node_id = 12 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 13 : i64}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 15 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 2 : i64, min = 2 : i64}], node_id = 16 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 19 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
            }
          }
        }

        // Explicit strong makes the operand fail when pending. Its negation
        // is weak and succeeds nonvacuously because the operand failed.
        talos.sv.symbol.procedural_block @s30 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 31 : i64}> {
            talos.sv.assertion.clocking <{node_id = 32 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 33 : i64}> {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 35 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.strong_weak <{node_id = 36 : i64, strength = 0 : i32}> {
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 2 : i64, min = 2 : i64}], node_id = 37 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 38 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 40 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 43 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "not-strong-pass", node_id = 44 : i64, semantic_type = !talos.ranged_packed_array<119 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
          }
        }

        // Cover property observes the same nonvacuous negated-strong success.
        talos.sv.symbol.procedural_block @s50 <{hierarchical_name = "top", node_id = 50 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 51 : i64}> {
            talos.sv.assertion.clocking <{node_id = 52 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 53 : i64}> {
                talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 55 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.strong_weak <{node_id = 56 : i64, strength = 0 : i32}> {
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 2 : i64, min = 2 : i64}], node_id = 57 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 58 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 60 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 62 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 63 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "cover-not-strong-pass", node_id = 64 : i64, semantic_type = !talos.ranged_packed_array<167 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
          }
        }

        // A sequence used by cover property is strong by default. Negation
        // therefore makes the outer property weak, and an incomplete operand
        // produces a nonvacuous cover hit at EOS.
        talos.sv.symbol.procedural_block @s70 <{hierarchical_name = "top", node_id = 70 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 71 : i64}> {
            talos.sv.assertion.clocking <{node_id = 72 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 73 : i64}> {
                talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 75 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 2 : i64, min = 2 : i64}], node_id = 76 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 77 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 78 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 79 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 81 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 82 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "cover-not-default-pass", node_id = 83 : i64, semantic_type = !talos.ranged_packed_array<175 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
          }
        }

        // Explicit weak makes the operand succeed vacuously when pending.
        // Negation turns that completion into an outer strong failure, so a
        // cover property must not report an EOS hit.
        talos.sv.symbol.procedural_block @s90 <{hierarchical_name = "top", node_id = 90 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 91 : i64}> {
            talos.sv.assertion.clocking <{node_id = 92 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 93 : i64}> {
                talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 95 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.strong_weak <{node_id = 96 : i64, strength = 1 : i32}> {
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 2 : i64, min = 2 : i64}], node_id = 97 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 98 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 99 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 100 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 101 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 102 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 103 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "cover-not-weak-pass", node_id = 104 : i64, semantic_type = !talos.ranged_packed_array<151 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
          }
        }

        // Explicit strength is semantically relevant even for a one-cycle
        // operand, but there is no pending state and therefore no EOS actor.
        talos.sv.symbol.procedural_block @s110 <{hierarchical_name = "top", node_id = 110 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 111 : i64}> {
            talos.sv.assertion.clocking <{node_id = 112 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 113 : i64}> {
                talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 115 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.strong_weak <{node_id = 116 : i64, strength = 0 : i32}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 117 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 118 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 119 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 120 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "not-strong-one-cycle-pass", node_id = 121 : i64, semantic_type = !talos.ranged_packed_array<199 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// `not (a ##2 b)` has a weak operand and therefore a strong outer property.
// Its pending attempts dispatch the assertion failure callback at EOS.
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_eos_report.11.strong(
// CHECK: concurrent assertion failed
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_eos.11.strong(
// CHECK-COUNT-2: simulation.spawn @unit_0.$concurrent_eos_report.11.strong
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.negated_operand_end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.strong_weak_monitor
// CHECK-SAME: simulation.temporal_property_negation
// CHECK: simulation.spawn @unit_0.$concurrent_eos.11.strong

// `not strong(a ##2 b)` is weak, but its EOS success is nonvacuous because
// it is the inverse of an operand failure. Assert and cover both dispatch it.
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_eos_report.31.weak(
// CHECK: simulation.bytes.constant "not-strong-pass"
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_eos.31.weak(
// CHECK-COUNT-2: simulation.spawn @unit_1.$concurrent_eos_report.31.weak
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.negated_operand_end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.temporal_property_negation
// CHECK: simulation.spawn @unit_1.$concurrent_eos.31.weak
// An operand failure at either age dispatches the explicit outer pass action;
// an operand success dispatches the outer assertion's default failure.
// CHECK: simulation.spawn @unit_1.fork.31.0.0
// CHECK: simulation.spawn @unit_1.fork.31.1.2
// CHECK: simulation.spawn @unit_1.fork.31.0.0

// CHECK-LABEL: simulation.func private @unit_2.$concurrent_eos_report.51.weak(
// CHECK: simulation.bytes.constant "cover-not-strong-pass"
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_eos.51.weak(
// CHECK-COUNT-2: simulation.spawn @unit_2.$concurrent_eos_report.51.weak
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: simulation.end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.negated_operand_end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.temporal_property_negation
// CHECK: simulation.spawn @unit_2.$concurrent_eos.51.weak
// CHECK-COUNT-2: simulation.spawn @unit_2.fork.51.0.0

// Default cover-property strength is strong before negation, so this matches
// the explicit-strong cover behavior without a strong_weak source op.
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_eos_report.71.weak(
// CHECK: simulation.bytes.constant "cover-not-default-pass"
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_eos.71.weak(
// CHECK-COUNT-2: simulation.spawn @unit_3.$concurrent_eos_report.71.weak
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: simulation.end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.negated_operand_end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.temporal_property_negation
// CHECK: simulation.spawn @unit_3.$concurrent_eos.71.weak

// Explicit weak pending success is inverted to a strong cover-property
// failure. It creates no EOS cover hit, while live operand failures still do.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: simulation.end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.negated_operand_end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.temporal_property_negation
// CHECK-NOT: $concurrent_eos
// CHECK-COUNT-2: simulation.spawn @unit_4.fork.91.0.0
// CHECK-NOT: $concurrent_eos

// An explicitly strong one-cycle operand takes the temporal negation route,
// inverts the live result, and allocates no EOS coordinator.
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-SAME: simulation.end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.negated_operand_end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.temporal_property_negation
// CHECK-NOT: $concurrent_eos
// CHECK: simulation.spawn @unit_5.fork.111.0.0
// CHECK-NOT: $concurrent_eos
