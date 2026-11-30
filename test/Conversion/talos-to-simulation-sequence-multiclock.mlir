// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

// A new aggregate token begins on every clk0 edge. Its leading ##1 waits for
// the next clk0 edge before sampling out0, then the cross-clock ##1 waits for
// the nearest strictly subsequent clk1 edge whose computed iff is true.
// Overlap is represented by two bounded counters rather than one detached
// actor per source occurrence.
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.clk0 <{hierarchical_name = "top.clk0", lifetime = 1 : i32, name = "clk0", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.clk1 <{hierarchical_name = "top.clk1", lifetime = 1 : i32, name = "clk1", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.out0 <{hierarchical_name = "top.out0", lifetime = 1 : i32, name = "out0", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s8.out1 <{hierarchical_name = "top.out1", lifetime = 1 : i32, name = "out1", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.sequence @s9.seq <{has_default_instance = true, hierarchical_name = "top.seq", name = "seq", node_id = 9 : i64, port_count = 0 : i64, port_paths = [], port_symbols = []}> {
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 11 : i64}> {
            talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 12 : i64, repetition_is_unbounded = false}> {
              talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 13 : i64, referenced_path = "top.seq", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.seq, semantic_type = !talos.sequence}> {
                talos.sv.assertion.clocking <{node_id = 14 : i64}> {
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 15 : i64}> {
                    talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.clk0", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk0, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.binary <{node_id = 39 : i64,
                      operator_kind = 0 : i32}> {
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 1 : i64, min = 1 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 17 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 18 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.out0", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.out0, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                    talos.sv.assertion.clocking <{node_id = 20 : i64}> {
                      talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 21 : i64}> {
                        talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.clk1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk1, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                        }
                        talos.sv.expression.binary_op <{node_id = 25 : i64, operator_kind = 19 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                          talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.out0", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.out0, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                          }
                          talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.out1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.out1, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                          }
                        }
                      }
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 23 : i64, repetition_is_unbounded = false}> {
                        talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.out1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.out1, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                        }
                      }
                    }
                  }
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 1 : i64, min = 1 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 40 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 41 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.out1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.out1, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                    talos.sv.assertion.clocking <{node_id = 43 : i64}> {
                      talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 44 : i64}> {
                        talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.clk1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk1, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                        }
                        talos.sv.expression.binary_op <{node_id = 46 : i64, operator_kind = 19 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                          talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.out0", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.out0, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                          }
                          talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.out1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.out1, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                          }
                        }
                      }
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 49 : i64, repetition_is_unbounded = false}> {
                        talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.out0", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.out0, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: domain = 0 : i32
// CHECK-SAME: home_region = 8 : i32
// CHECK-SAME: simulation.multiclock_sequence_coordinator
// CHECK: simulation.suspend.clock_set %arg1, %arg2{{.*}}conditions 0 edges [1, 1] indices [-1, -1] site
// CHECK: simulation.assert.clock_occurrence.consume
// CHECK: arith.select
// CHECK: simulation.assert.sampled_read %arg0 from %arg3
// CHECK: simulation.assert.sampled_read %arg0 from %arg4
// CHECK-NOT: simulation.multiclock_sequence_attempt_actor
