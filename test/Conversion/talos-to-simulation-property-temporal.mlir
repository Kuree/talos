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

        // nexttime a defaults to a one-cycle delay.
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 11 : i64}> {
            talos.sv.assertion.clocking <{node_id = 12 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 13 : i64}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 15 : i64, operator_kind = 1 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 16 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
            }
          }
        }

        // Strong nexttime has the same live-clock transition, while retaining
        // its distinct semantic operator for future end-of-simulation closure.
        talos.sv.symbol.procedural_block @s20 <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 21 : i64}> {
            talos.sv.assertion.clocking <{node_id = 22 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 23 : i64}> {
                talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = true, node_id = 25 : i64, operator_kind = 2 : i32, range_is_unbounded = false, range_max = 2 : i64, range_min = 2 : i64}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 26 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
            }
          }
        }

        // Finite always starts the bounded operand at every selected age.
        talos.sv.symbol.procedural_block @s30 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 31 : i64}> {
            talos.sv.assertion.clocking <{node_id = 32 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 33 : i64}> {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = true, node_id = 35 : i64, operator_kind = 3 : i32, range_is_unbounded = false, range_max = 3 : i64, range_min = 1 : i64}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 36 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
            }
          }
        }

        talos.sv.symbol.procedural_block @s40 <{hierarchical_name = "top", node_id = 40 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 41 : i64}> {
            talos.sv.assertion.clocking <{node_id = 42 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 43 : i64}> {
                talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = true, node_id = 45 : i64, operator_kind = 4 : i32, range_is_unbounded = false, range_max = 3 : i64, range_min = 1 : i64}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 46 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
            }
          }
        }

        // Eventually keeps one alternative endpoint for each selected age.
        talos.sv.symbol.procedural_block @s50 <{hierarchical_name = "top", node_id = 50 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 51 : i64}> {
            talos.sv.assertion.clocking <{node_id = 52 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 53 : i64}> {
                talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = true, node_id = 55 : i64, operator_kind = 5 : i32, range_is_unbounded = false, range_max = 3 : i64, range_min = 1 : i64}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 56 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
            }
          }
        }

        talos.sv.symbol.procedural_block @s60 <{hierarchical_name = "top", node_id = 60 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 61 : i64}> {
            talos.sv.assertion.clocking <{node_id = 62 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 63 : i64}> {
                talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = true, node_id = 65 : i64, operator_kind = 6 : i32, range_is_unbounded = false, range_max = 3 : i64, range_min = 1 : i64}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 66 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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

// nexttime starts at age one, while s_nexttime[2] starts at age two.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: arith.constant 2 : i64
// CHECK: simulation.assert.sampled_read
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: arith.constant 4 : i64
// CHECK: simulation.assert.sampled_read

// Both finite always variants are one deterministic conjunction across ages.
// The predicate is sampled once per clock and shared by all active ages.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.assert.sampled_read
// CHECK: arith.andi
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.assert.sampled_read
// CHECK: arith.andi

// Both finite eventually variants retain one endpoint alternative per age.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: simulation.branching_sequence_alternatives = 3 : i64
// CHECK-COUNT-1: simulation.assert.sampled_read
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-SAME: simulation.branching_sequence_alternatives = 3 : i64
// CHECK-COUNT-1: simulation.assert.sampled_read
