// RUN: %split-file %s %t
// RUN: not talos-opt %t/nested.mlir '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=STRENGTH
// RUN: not talos-opt %t/and-composed.mlir '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=STRENGTH

// STRENGTH: error: branching implication/followed-by consequents with mixed or phase-sensitive intrinsic temporal strength require per-progress end-of-simulation completion metadata

//--- nested.mlir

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
        talos.sv.symbol.variable @s8.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          // (a or b) |-> nexttime s_nexttime c changes its completion rule
          // after the first consequent clock and therefore needs per-phase
          // EOS metadata rather than one global strength bit.
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 10 : i64}> {
            talos.sv.assertion.clocking <{node_id = 11 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 12 : i64}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.binary <{node_id = 14 : i64, operator_kind = 11 : i32}> {
                talos.sv.assertion.binary <{node_id = 15 : i64, operator_kind = 1 : i32}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 16 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 18 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
                talos.sv.assertion.unary <{has_range = false, node_id = 20 : i64, operator_kind = 1 : i32, range_is_unbounded = false}> {
                  talos.sv.assertion.unary <{has_range = false, node_id = 21 : i64, operator_kind = 2 : i32, range_is_unbounded = false}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 22 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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

//--- and-composed.mlir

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
        talos.sv.symbol.variable @s8.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          // The trace-level conjunction used to erase weak nexttime presence:
          // false (weak) combined with the directive-default sentinel became
          // the sentinel. Raw-syntax admission must still reject this shape.
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 10 : i64}> {
            talos.sv.assertion.clocking <{node_id = 11 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 12 : i64}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.binary <{node_id = 14 : i64, operator_kind = 11 : i32}> {
                talos.sv.assertion.binary <{node_id = 15 : i64, operator_kind = 1 : i32}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 16 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 18 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
                talos.sv.assertion.binary <{node_id = 20 : i64, operator_kind = 0 : i32}> {
                  talos.sv.assertion.unary <{has_range = false, node_id = 21 : i64, operator_kind = 1 : i32, range_is_unbounded = false}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 22 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 24 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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
