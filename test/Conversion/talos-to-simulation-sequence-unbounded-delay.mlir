// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null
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
        talos.sv.symbol.port @s11.hit <{direction = 1 : i32, hierarchical_name = "top.hit", name = "hit", node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s12.hit <{hierarchical_name = "top.hit", lifetime = 1 : i32, name = "hit", node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.statement_block @s13.ap <{block_kind = 0 : i32, hierarchical_name = "top.ap", name = "ap", node_id = 13 : i64}> {
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 14 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.ap", block_symbol = @s1.$root::@s3.top::@s4.top::@s13.ap, node_id = 15 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 16 : i64}> {
              talos.sv.assertion.clocking <{node_id = 17 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 18 : i64}> {
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                // a ##1 a ##[2:$] b exercises both bounded-prefix and warm-up
                // live-token bitsets in the compact monitor.
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}, {is_unbounded = true, min = 2 : i64}], node_id = 20 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 21 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 200 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 201 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 23 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 25 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 26 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.hit, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 28 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 29 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "1", is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.hit, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 34 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b0", is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 35 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "0", is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s15.sp <{block_kind = 0 : i32, hierarchical_name = "top.sp", name = "sp", node_id = 37 : i64}> {
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 38 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.sp", block_symbol = @s1.$root::@s3.top::@s4.top::@s15.sp, node_id = 39 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 40 : i64}> {
              talos.sv.assertion.clocking <{node_id = 41 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 42 : i64}> {
                  talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.strong_weak <{node_id = 44 : i64, strength = 0 : i32}> {
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = true, min = 0 : i64}], node_id = 45 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 46 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 48 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.hit, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 53 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 54 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "1", is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 55 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 56 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 57 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.hit, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 59 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b0", is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 60 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "0", is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 61 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s17.cs <{block_kind = 0 : i32, hierarchical_name = "top.cs", name = "cs", node_id = 62 : i64}> {
        }
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top", node_id = 63 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.cs", block_symbol = @s1.$root::@s3.top::@s4.top::@s17.cs, node_id = 64 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 3 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 65 : i64}> {
              talos.sv.assertion.clocking <{node_id = 66 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 67 : i64}> {
                  talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = true, min = 1 : i64}], node_id = 69 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 70 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 71 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 72 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 74 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 75 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.hit, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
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

// The ordinary assert sequence is weak at finite end of simulation. Its
// warm-up queue is counted by a compact bits &= bits - 1 loop and eligible
// tokens by an integer load; this uses the same SSA in native and bytecode.
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_eos_count.16.delay_weak(
// CHECK-SAME: schedule.concurrent_eos_counted
// CHECK: simulation.ref.load
// CHECK: arith.subi
// CHECK: arith.andi
// CHECK: arith.addi
// CHECK: simulation.spawn @unit_0.fork.16.0.0
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.persistent_delay_aggregate_tokens
// CHECK-SAME: simulation.persistent_delay_minimum = 2 : i64
// CHECK-SAME: simulation.persistent_delay_prefix_horizon = 2 : i64
// CHECK: simulation.spawn @unit_0.$concurrent_eos_count.16.delay_weak
// CHECK: simulation.assert.sampled_read
// CHECK: arith.shli
// CHECK: simulation.assert.sampled_read
// CHECK: arith.select
// CHECK: arith.subi

// Explicit strong qualification fails every still-pending token at EOS.
// M=0 needs no warm-up queue, so the coordinator captures one count.
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_eos_count.40.delay_strong(
// CHECK-SAME: schedule.concurrent_eos_counted
// CHECK-COUNT-1: simulation.ref.load
// CHECK: simulation.spawn @unit_1.fork.40.1.1
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.persistent_delay_minimum = 0 : i64
// CHECK-SAME: simulation.strong_weak_monitor
// CHECK: simulation.spawn @unit_1.$concurrent_eos_count.40.delay_strong
// CHECK-COUNT-2: simulation.assert.sampled_read

// Cover sequence keeps eligible tokens after a match so every later true
// terminal preserves the LRM's per-endpoint match multiplicity. It has no EOS
// coordinator because an incomplete sequence is not a cover hit.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: simulation.persistent_delay_aggregate_tokens
// CHECK-SAME: simulation.persistent_delay_all_matches
// CHECK-SAME: simulation.persistent_delay_minimum = 1 : i64
// CHECK-NOT: concurrent_eos_count
// CHECK-COUNT-2: simulation.assert.sampled_read
// CHECK: arith.select
// CHECK: arith.subi
