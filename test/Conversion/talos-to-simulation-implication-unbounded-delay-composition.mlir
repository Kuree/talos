// RUN: %split-file %s %t
// RUN: talos-opt %t/multicycle-antecedent.mlir '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=MULTICYCLE
// RUN: talos-opt %t/explicit-prefix.mlir '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=PREFIX
// RUN: talos-opt %t/explicit-prefix.mlir '--lower-talos-to-sim=opt-level=3' -o /dev/null
// RUN: talos-opt %t/explicit-prefix.mlir '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

// The multicycle antecedent and unbounded consequent share one automaton
// attempt (IEEE 1800-2023 16.9.2 and 16.12.7, lrm-2023.txt:26022–26032,
// 28961–28969). The predicates feed counted state after the resolved edge.
// MULTICYCLE-LABEL: simulation.func private @unit_0.$concurrent_eos.9.fail.automaton_fail(
// MULTICYCLE: simulation.ref.load
// MULTICYCLE-LABEL: simulation.func private @unit_0(
// MULTICYCLE: simulation.suspend.edge
// MULTICYCLE: simulation.assert.sampled_read {{.*}} from %arg2
// MULTICYCLE: simulation.assert.sampled_read {{.*}} from %arg3
// MULTICYCLE: arith.addi

// A successful antecedent is handed off for one clock and then activates,
// rather than bypasses, the two-cycle deterministic prefix. Prefix failures
// join the monitor's counted failure path. The observable pass action keeps
// the prefix, warm-up, eligible, and handoff state live through finite end.
// PREFIX-LABEL: simulation.func private @unit_0.$concurrent_eos_count.109.delay_weak(
// PREFIX-COUNT-4: simulation.ref.load
// PREFIX-LABEL: simulation.func private @unit_0(
// PREFIX-SAME: simulation.persistent_delay_implication
// PREFIX-SAME: simulation.persistent_delay_minimum = 1 : i64
// PREFIX-SAME: simulation.persistent_delay_nonoverlapped
// PREFIX-SAME: simulation.persistent_delay_prefix_horizon = 2 : i64
// The antecedent/prefix share a, and the prefix/terminal share b. Each static
// symbol is sampled once for the complete Observed transition.
// PREFIX: simulation.assert.sampled_read %{{.*}} from %arg2
// PREFIX: simulation.ref.load
// PREFIX: arith.cmpi ne
// PREFIX: simulation.ref.store
// PREFIX: arith.andi
// PREFIX: arith.cmpi ne
// PREFIX: arith.andi
// PREFIX: arith.extui
// PREFIX: simulation.assert.sampled_read %{{.*}} from %arg3
// Terminal success is dispatched before older/current prefix failures, which
// in turn precede the current false-antecedent vacuous success.
// PREFIX-NOT: simulation.assert.sampled_read
// PREFIX: simulation.spawn @unit_0.fork.109.0.0
// PREFIX: simulation.spawn @unit_0.fork.109.1.2
// PREFIX: simulation.spawn @unit_0.fork.109.0.0

//--- multicycle-antecedent.mlir

module {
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
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 9 : i64}> {
            talos.sv.assertion.clocking <{node_id = 10 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 11 : i64}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.binary <{node_id = 13 : i64, operator_kind = 11 : i32}> {
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 14 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 15 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = true, min = 1 : i64}], node_id = 19 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 20 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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

//--- explicit-prefix.mlir

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @p0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 100 : i64}> {
  }
  talos.sv.symbol.root @p1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 101 : i64}> {
    talos.sv.symbol.compilation_unit @p2 <{hierarchical_name = "$unit", node_id = 102 : i64}> {
    }
    talos.sv.symbol.instance @p3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 103 : i64, referenced_path = "top", referenced_symbol = @p0.top}> {
      talos.sv.symbol.instance_body @p4.top <{hierarchical_name = "top", name = "top", node_id = 104 : i64}> {
        talos.sv.symbol.variable @p5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 105 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @p6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 106 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @p7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 107 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @p8 <{hierarchical_name = "top", node_id = 108 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 109 : i64}> {
            talos.sv.assertion.clocking <{node_id = 110 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 111 : i64}> {
                talos.sv.expression.named_value <{node_id = 112 : i64, referenced_path = "top.clk", referenced_symbol = @p1.$root::@p3.top::@p4.top::@p5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.binary <{node_id = 113 : i64, operator_kind = 12 : i32}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 114 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.a", referenced_symbol = @p1.$root::@p3.top::@p4.top::@p6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}, {is_unbounded = true, min = 1 : i64}], node_id = 116 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 117 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 118 : i64, referenced_path = "top.b", referenced_symbol = @p1.$root::@p3.top::@p4.top::@p7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 119 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 120 : i64, referenced_path = "top.a", referenced_symbol = @p1.$root::@p3.top::@p4.top::@p6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 121 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "top.b", referenced_symbol = @p1.$root::@p3.top::@p4.top::@p7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 123 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 124 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "top.b", referenced_symbol = @p1.$root::@p3.top::@p4.top::@p7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.named_value <{node_id = 126 : i64, referenced_path = "top.a", referenced_symbol = @p1.$root::@p3.top::@p4.top::@p6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}
