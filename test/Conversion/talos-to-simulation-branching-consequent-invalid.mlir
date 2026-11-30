// RUN: not talos-opt %s '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s

// A combined bounded consequent may branch temporally, but a nested
// first_match needs per-obligation priority state and remains diagnosed.
// CHECK: error: combined branching implication/followed-by currently requires bounded consequent alternatives without retained nested first_match boundaries, vacuous alternatives, or match items and at most 256 antecedent/consequent alternative pairs

module {
  talos.sv.symbol.definition @s0.combined_temporal_invalid <{definition_kind = 0 : i32, hierarchical_name = "combined_temporal_invalid", name = "combined_temporal_invalid", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.combined_temporal_invalid <{hierarchical_name = "combined_temporal_invalid", is_uninstantiated = false, name = "combined_temporal_invalid", node_id = 3 : i64, referenced_path = "combined_temporal_invalid", referenced_symbol = @s0.combined_temporal_invalid}> {
      talos.sv.symbol.instance_body @s4.combined_temporal_invalid <{hierarchical_name = "combined_temporal_invalid", name = "combined_temporal_invalid", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.port @s5.clk <{direction = 0 : i32, hierarchical_name = "combined_temporal_invalid.clk", name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "combined_temporal_invalid.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s7.a <{direction = 0 : i32, hierarchical_name = "combined_temporal_invalid.a", name = "a", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s8.a <{hierarchical_name = "combined_temporal_invalid.a", lifetime = 1 : i32, name = "a", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s9.b <{direction = 0 : i32, hierarchical_name = "combined_temporal_invalid.b", name = "b", node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s10.b <{hierarchical_name = "combined_temporal_invalid.b", lifetime = 1 : i32, name = "b", node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s11.c <{direction = 0 : i32, hierarchical_name = "combined_temporal_invalid.c", name = "c", node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s12.c <{hierarchical_name = "combined_temporal_invalid.c", lifetime = 1 : i32, name = "c", node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s13.d <{direction = 0 : i32, hierarchical_name = "combined_temporal_invalid.d", name = "d", node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s14.d <{hierarchical_name = "combined_temporal_invalid.d", lifetime = 1 : i32, name = "d", node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "combined_temporal_invalid", node_id = 15 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 16 : i64}> {
            talos.sv.assertion.clocking <{node_id = 17 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 18 : i64}> {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "combined_temporal_invalid.clk", referenced_symbol = @s1.$root::@s3.combined_temporal_invalid::@s4.combined_temporal_invalid::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.binary <{node_id = 20 : i64, operator_kind = 11 : i32}> {
                talos.sv.assertion.binary <{node_id = 21 : i64, operator_kind = 1 : i32}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 22 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "combined_temporal_invalid.a", referenced_symbol = @s1.$root::@s3.combined_temporal_invalid::@s4.combined_temporal_invalid::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 24 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "combined_temporal_invalid.b", referenced_symbol = @s1.$root::@s3.combined_temporal_invalid::@s4.combined_temporal_invalid::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.assertion.binary <{node_id = 26 : i64, operator_kind = 1 : i32}> {
                  talos.sv.assertion.first_match <{match_item_count = 0 : i64, node_id = 27 : i64}> {
                    talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 2 : i64, min = 1 : i64}], node_id = 28 : i64}> {
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 29 : i64, repetition_is_unbounded = false}> {
                        talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "combined_temporal_invalid.c", referenced_symbol = @s1.$root::@s3.combined_temporal_invalid::@s4.combined_temporal_invalid::@s12.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                        }
                      }
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 31 : i64, repetition_is_unbounded = false}> {
                        talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "combined_temporal_invalid.d", referenced_symbol = @s1.$root::@s3.combined_temporal_invalid::@s4.combined_temporal_invalid::@s14.d, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                        }
                      }
                    }
                  }
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 3 : i64, min = 3 : i64}], node_id = 33 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 34 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "combined_temporal_invalid.c", referenced_symbol = @s1.$root::@s3.combined_temporal_invalid::@s4.combined_temporal_invalid::@s12.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 36 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "combined_temporal_invalid.d", referenced_symbol = @s1.$root::@s3.combined_temporal_invalid::@s4.combined_temporal_invalid::@s14.d, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 38 : i64}> {
            }
          }
        }
      }
    }
  }
}
