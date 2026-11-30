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
        talos.sv.symbol.variable @s8.hit <{hierarchical_name = "top.hit", lifetime = 1 : i32, name = "hit", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }

        // b ##1 a[->2:3] ##1 b
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 11 : i64}> {
            talos.sv.assertion.clocking <{node_id = 12 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 13 : i64}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 15 : i64}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 16 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 18 : i64, repetition_is_unbounded = false, repetition_kind = 2 : i32, repetition_max = 3 : i64, repetition_min = 2 : i64}> {
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 20 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hit, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
          }
        }

        // b ##1 a[=2:3] ##1 b
        talos.sv.symbol.procedural_block @s30 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 31 : i64}> {
            talos.sv.assertion.clocking <{node_id = 32 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 33 : i64}> {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 35 : i64}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 36 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 38 : i64, repetition_is_unbounded = false, repetition_kind = 1 : i32, repetition_max = 3 : i64, repetition_min = 2 : i64}> {
                  talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 40 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hit, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
          }
        }

        // A terminal-free goto repetition succeeds on its minimum-th match.
        talos.sv.symbol.procedural_block @s50 <{hierarchical_name = "top", node_id = 50 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 51 : i64}> {
            talos.sv.assertion.clocking <{node_id = 52 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 53 : i64}> {
                talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 55 : i64, repetition_is_unbounded = false, repetition_kind = 2 : i32, repetition_max = 3 : i64, repetition_min = 2 : i64}> {
                talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 57 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 58 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hit, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
          }
        }

        // a[=1:2] |=> b
        talos.sv.symbol.procedural_block @s70 <{hierarchical_name = "top", node_id = 70 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = false, node_id = 71 : i64}> {
            talos.sv.assertion.clocking <{node_id = 72 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 73 : i64}> {
                talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.binary <{node_id = 75 : i64, operator_kind = 12 : i32}> {
                talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 76 : i64, repetition_is_unbounded = false, repetition_kind = 1 : i32, repetition_max = 2 : i64, repetition_min = 1 : i64}> {
                  talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 78 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 80 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 81 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hit, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// The common goto form becomes a bounded aggregate token DFA. There is no
// detached attempt actor: only a success-count loop spawns the Reactive action.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.persistent_repetition_dfa
// CHECK-SAME: simulation.persistent_repetition_kind = "goto"
// CHECK-SAME: simulation.persistent_repetition_max = 3 : i64
// CHECK-SAME: simulation.persistent_repetition_min = 2 : i64
// CHECK-SAME: simulation.persistent_repetition_states = 5 : i64
// CHECK-COUNT-2: simulation.assert.sampled_read
// CHECK: arith.addi
// CHECK: arith.subi

// Nonconsecutive repetition retains its trailing !a wait after an eligible
// occurrence; it uses the same fixed-size aggregate token representation.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.persistent_repetition_dfa
// CHECK-SAME: simulation.persistent_repetition_kind = "nonconsecutive"
// CHECK-SAME: simulation.persistent_repetition_max = 3 : i64
// CHECK-SAME: simulation.persistent_repetition_min = 2 : i64
// CHECK-SAME: simulation.persistent_repetition_states = 4 : i64
// CHECK-COUNT-2: simulation.assert.sampled_read
// CHECK: arith.addi
// CHECK: arith.subi

// A terminal-free repetition samples only its repeated boolean and still uses
// a count loop to preserve one cover action per successful property attempt.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: simulation.persistent_repetition_kind = "goto"
// CHECK-SAME: simulation.persistent_repetition_states = 2 : i64
// CHECK-COUNT-1: simulation.assert.sampled_read
// CHECK: arith.subi

// A persistent implication antecedent keeps an aggregate DFA. Nonoverlap uses
// counted handoffs, including continuation states for later legal endpoints.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: simulation.persistent_antecedent_handoff_states = 4 : i64
// CHECK-SAME: simulation.persistent_repetition_antecedent
// CHECK-SAME: simulation.persistent_repetition_kind = "nonconsecutive"
// CHECK-SAME: simulation.persistent_repetition_nonoverlapped
// CHECK-SAME: simulation.persistent_repetition_states = 3 : i64
// CHECK-COUNT-2: simulation.assert.sampled_read
