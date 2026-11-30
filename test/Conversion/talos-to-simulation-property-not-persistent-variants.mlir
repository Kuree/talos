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
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 12 : i64}> {
            talos.sv.assertion.clocking <{node_id = 13 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 14 : i64}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 16 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.binary <{node_id = 17 : i64, operator_kind = 8 : i32}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 18 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 20 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$info", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 23 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "u0-pass", node_id = 24 : i64, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 25 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$info", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 26 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "u0-fail", node_id = 27 : i64, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 28 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 29 : i64}> {
            talos.sv.assertion.clocking <{node_id = 30 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 31 : i64}> {
                talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 33 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.binary <{node_id = 34 : i64, operator_kind = 9 : i32}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 35 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 37 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$info", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 40 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "u1-hit", node_id = 41 : i64, semantic_type = !talos.ranged_packed_array<47 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 42 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 43 : i64}> {
            talos.sv.assertion.clocking <{node_id = 44 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 45 : i64}> {
                talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 47 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 48 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 49 : i64, repetition_is_unbounded = true, repetition_kind = 2 : i32, repetition_min = 2 : i64}> {
                    talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 51 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 53 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$info", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 54 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "u2-pass", node_id = 55 : i64, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 56 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$info", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 57 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "u2-fail", node_id = 58 : i64, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 59 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 60 : i64}> {
            talos.sv.assertion.clocking <{node_id = 61 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 62 : i64}> {
                talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 64 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 65 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 66 : i64, repetition_is_unbounded = true, repetition_kind = 1 : i32, repetition_min = 2 : i64}> {
                    talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 68 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 70 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$info", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 71 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "u3-hit", node_id = 72 : i64, semantic_type = !talos.ranged_packed_array<47 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

// Inclusive weak until retains its distinct transition equation. Negation
// swaps both live callbacks, and its weak EOS success becomes outer failure.
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_eos_count.12.until_weak(
// CHECK: simulation.spawn @unit_0.fork.12.1.1
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.negated_operand_end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.persistent_until_inclusive
// CHECK-SAME: simulation.persistent_until_kind = "until_with"
// CHECK-SAME: simulation.temporal_property_negation
// CHECK: simulation.spawn @unit_0.$concurrent_eos_count.12.until_weak
// CHECK: simulation.spawn @unit_0.fork.12.1.1
// CHECK: simulation.spawn @unit_0.fork.12.0.0

// Inclusive strong until under cover has strong-failure EOS and live failure
// counts inverted into hits, while operand successes remain silent.
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_eos_count.29.until_strong(
// CHECK: simulation.spawn @unit_1.fork.29.0.0
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.negated_operand_end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.persistent_until_inclusive
// CHECK-SAME: simulation.persistent_until_kind = "s_until_with"
// CHECK-SAME: simulation.persistent_until_strong
// CHECK-SAME: simulation.temporal_property_negation
// CHECK: simulation.spawn @unit_1.$concurrent_eos_count.29.until_strong
// CHECK: simulation.spawn @unit_1.fork.29.0.0
// CHECK-NOT: simulation.spawn @unit_1.fork

// Goto repetition plus a terminal continuation uses four distinct aggregate
// DFA cells. Every weak EOS completion and terminal success becomes failure
// after negation; an X/Z gap becomes a live pass, and the EOS coordinator
// counts all four cells.
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_eos_count.43.repetition_weak(
// CHECK-COUNT-4: simulation.ref.load
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.spawn @unit_2.fork.43.1.1
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: simulation.end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.negated_operand_end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.persistent_repetition_kind = "goto"
// CHECK-SAME: simulation.persistent_repetition_min = 2 : i64
// CHECK-SAME: simulation.persistent_repetition_states = 4 : i64
// CHECK-SAME: simulation.persistent_repetition_unbounded
// CHECK-SAME: simulation.temporal_property_negation
// CHECK-COUNT-4: simulation.ref.alloc
// CHECK-NOT: simulation.ref.alloc
// CHECK: simulation.spawn @unit_2.$concurrent_eos_count.43.repetition_weak
// CHECK: simulation.spawn @unit_2.fork.43.1.1
// CHECK: simulation.spawn @unit_2.fork.43.0.0

// Nonconsecutive repetition has a different three-cell DFA. Cover's strong
// operand failure at EOS becomes one hit per counted attempt; terminal
// successes invert to silent failures, while an X/Z gap is an operand failure
// and therefore produces the negated property's live pass.
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_eos_count.60.repetition_strong(
// CHECK-COUNT-3: simulation.ref.load
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.spawn @unit_3.fork.60.0.0
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: simulation.end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.negated_operand_end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.persistent_repetition_kind = "nonconsecutive"
// CHECK-SAME: simulation.persistent_repetition_min = 2 : i64
// CHECK-SAME: simulation.persistent_repetition_states = 3 : i64
// CHECK-SAME: simulation.persistent_repetition_unbounded
// CHECK-SAME: simulation.temporal_property_negation
// CHECK-COUNT-3: simulation.ref.alloc
// CHECK-NOT: simulation.ref.alloc
// CHECK: simulation.spawn @unit_3.$concurrent_eos_count.60.repetition_strong
// CHECK: simulation.spawn @unit_3.fork.60.0.0
