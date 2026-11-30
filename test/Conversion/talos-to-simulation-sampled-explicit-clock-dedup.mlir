// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Two properties sampling $past under the same explicit clock share a single
// alternate-clock sampler rather than each spawning their own.
//
//   module native_sampled_explicit_clock_dedup;   // --std=1800-2023
//     logic main_clk = 0, alternate_clk = 0, data = 0, gate = 1;
//     first: assert property (@(posedge main_clk)
//         $past(data, 1, gate, @(posedge alternate_clk)) === 1'b0);
//     second: assert property (@(posedge main_clk)
//         $past(data, 1, gate, @(posedge alternate_clk)) === 1'b0);
//   endmodule

module {
  talos.sv.symbol.definition @s0.native_sampled_explicit_clock_dedup <{definition_kind = 0 : i32, hierarchical_name = "native_sampled_explicit_clock_dedup", name = "native_sampled_explicit_clock_dedup", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.native_sampled_explicit_clock_dedup <{hierarchical_name = "native_sampled_explicit_clock_dedup", is_uninstantiated = false, name = "native_sampled_explicit_clock_dedup", node_id = 3 : i64, referenced_path = "native_sampled_explicit_clock_dedup", referenced_symbol = @s0.native_sampled_explicit_clock_dedup}> {
      talos.sv.symbol.instance_body @s4.native_sampled_explicit_clock_dedup <{hierarchical_name = "native_sampled_explicit_clock_dedup", name = "native_sampled_explicit_clock_dedup", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.main_clk <{hierarchical_name = "native_sampled_explicit_clock_dedup.main_clk", lifetime = 1 : i32, name = "main_clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          talos.sv.expression.conversion <{node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b0", is_signed = false} {
            talos.sv.expression.conversion <{node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "0", is_signed = true} {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.symbol.variable @s6.alternate_clk <{hierarchical_name = "native_sampled_explicit_clock_dedup.alternate_clk", lifetime = 1 : i32, name = "alternate_clk", node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          talos.sv.expression.conversion <{node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b0", is_signed = false} {
            talos.sv.expression.conversion <{node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "0", is_signed = true} {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.symbol.variable @s7.data <{hierarchical_name = "native_sampled_explicit_clock_dedup.data", lifetime = 1 : i32, name = "data", node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          talos.sv.expression.conversion <{node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b0", is_signed = false} {
            talos.sv.expression.conversion <{node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "0", is_signed = true} {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.symbol.variable @s8.gate <{hierarchical_name = "native_sampled_explicit_clock_dedup.gate", lifetime = 1 : i32, name = "gate", node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          talos.sv.expression.conversion <{node_id = 18 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_signed = false} {
            talos.sv.expression.conversion <{node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "1", is_signed = true} {
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s9.first <{block_kind = 0 : i32, hierarchical_name = "native_sampled_explicit_clock_dedup.first", name = "first", node_id = 21 : i64}> {
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "native_sampled_explicit_clock_dedup", node_id = 22 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "native_sampled_explicit_clock_dedup.first", block_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s9.first, node_id = 23 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 24 : i64}> {
              talos.sv.assertion.clocking <{node_id = 25 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 26 : i64}> {
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "native_sampled_explicit_clock_dedup.main_clk", referenced_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s5.main_clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 28 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.binary_op <{node_id = 29 : i64, operator_kind = 11 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 30 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, subroutine_kind = 0 : i32, system_library_cell = "work.native_sampled_explicit_clock_dedup", system_scope_path = "native_sampled_explicit_clock_dedup.first", system_scope_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s9.first}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "native_sampled_explicit_clock_dedup.data", referenced_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s7.data, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                      talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "native_sampled_explicit_clock_dedup.gate", referenced_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s8.gate, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.clocking_event <{node_id = 34 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                        talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 35 : i64}> {
                          talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "native_sampled_explicit_clock_dedup.alternate_clk", referenced_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s6.alternate_clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                          }
                        }
                      }
                    }
                    talos.sv.expression.conversion <{node_id = 37 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b0", is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 38 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 39 : i64}> {
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s11.second <{block_kind = 0 : i32, hierarchical_name = "native_sampled_explicit_clock_dedup.second", name = "second", node_id = 40 : i64}> {
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "native_sampled_explicit_clock_dedup", node_id = 41 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "native_sampled_explicit_clock_dedup.second", block_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s11.second, node_id = 42 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 43 : i64}> {
              talos.sv.assertion.clocking <{node_id = 44 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 45 : i64}> {
                  talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "native_sampled_explicit_clock_dedup.main_clk", referenced_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s5.main_clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 47 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.binary_op <{node_id = 48 : i64, operator_kind = 11 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 49 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, subroutine_kind = 0 : i32, system_library_cell = "work.native_sampled_explicit_clock_dedup", system_scope_path = "native_sampled_explicit_clock_dedup.second", system_scope_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s11.second}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "native_sampled_explicit_clock_dedup.data", referenced_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s7.data, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 51 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                      talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "native_sampled_explicit_clock_dedup.gate", referenced_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s8.gate, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.clocking_event <{node_id = 53 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                        talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 54 : i64}> {
                          talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "native_sampled_explicit_clock_dedup.alternate_clk", referenced_symbol = @s1.$root::@s3.native_sampled_explicit_clock_dedup::@s4.native_sampled_explicit_clock_dedup::@s6.alternate_clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                          }
                        }
                      }
                    }
                    talos.sv.expression.conversion <{node_id = 56 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b0", is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 57 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 58 : i64}> {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-COUNT-1: simulation.code_unit.decl {{[0-9]+}} in 0 always hierarchy {{.*}} debug "alternate-clock sampler"
// CHECK-COUNT-1: simulation.spawn {{.*clocked_sample.*}}
// CHECK-COUNT-1: simulation.assert.clocked_sample_update
