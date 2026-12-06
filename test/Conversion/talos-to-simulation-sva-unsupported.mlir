// RUN: %split-file %s %t
// RUN: talos-opt %t/unbounded-delay.mlir '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=DELAY
// RUN: talos-opt %t/nonconsecutive.mlir '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=NONCONSECUTIVE
// RUN: not talos-opt %t/always.mlir '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=ALWAYS
// RUN: not talos-opt %t/until.mlir '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=UNTIL
// RUN: not talos-opt %t/empty-property.mlir '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=EMPTY
// RUN: not talos-opt %t/empty-concat.mlir '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=EMPTY-CONCAT
// RUN: not talos-opt %t/unbounded-zero-repetition.mlir '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=UNBOUNDED-ZERO

// DELAY: simulation.code_unit.decl {{.*}}.$concurrent_eos.{{[0-9]+}}.fail.automaton_fail
// DELAY: simulation.suspend.edge
// DELAY: simulation.assert.sampled_read
// DELAY: arith.addi
// NONCONSECUTIVE: simulation.code_unit.decl {{.*}}.$concurrent_eos.{{[0-9]+}}.fail.automaton_fail
// NONCONSECUTIVE: simulation.suspend.edge
// NONCONSECUTIVE: simulation.assert.sampled_read
// NONCONSECUTIVE: arith.addi
// ALWAYS: error: SVA property operator 'always' currently requires its unbounded/no-range form over one deterministic one-cycle Boolean operand without locals or match items
// UNTIL: error: SVA property operator 'until' currently requires two deterministic one-cycle boolean operands without locals, match items, disable iff, or nested property composition
// EMPTY: error: a sequence used as a property cannot admit an empty match; use positive-delay concatenation to eliminate the empty match
// EMPTY-CONCAT: error: empty consecutive repetition [*0...] currently requires positive-delay concatenation that eliminates every empty endpoint
// UNBOUNDED-ZERO: error: unbounded sequence repetition [*] currently requires a minimum no greater than 63 on one Boolean term, optionally preceded by a deterministic bounded prefix and followed by ##1 plus one Boolean term; minimum zero requires that ##1 Boolean continuation so no empty property endpoint remains

//--- unbounded-delay.mlir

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
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              // The unbounded window may be followed by another sequence term
              // (IEEE 1800-2023 16.9.2, lrm-2023.txt:25983–26032).
              talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = true, min = 1 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 12 : i64}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 13 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 15 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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

//--- empty-property.mlir

module {
  talos.sv.symbol.definition @e0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 100 : i64}> {
  }
  talos.sv.symbol.root @e1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 101 : i64}> {
    talos.sv.symbol.compilation_unit @e2 <{hierarchical_name = "$unit", node_id = 102 : i64}> {
    }
    talos.sv.symbol.instance @e3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 103 : i64, referenced_path = "top", referenced_symbol = @e0.top}> {
      talos.sv.symbol.instance_body @e4.top <{hierarchical_name = "top", name = "top", node_id = 104 : i64}> {
        talos.sv.symbol.variable @e5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 105 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @e6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 106 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @e7 <{hierarchical_name = "top", node_id = 107 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 108 : i64}> {
            talos.sv.assertion.clocking <{node_id = 109 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 110 : i64}> {
                talos.sv.expression.named_value <{node_id = 111 : i64, referenced_path = "top.clk", referenced_symbol = @e1.$root::@e3.top::@e4.top::@e5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 112 : i64, repetition_is_unbounded = false, repetition_kind = 0 : i32, repetition_max = 0 : i64, repetition_min = 0 : i64}> {
                talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "top.a", referenced_symbol = @e1.$root::@e3.top::@e4.top::@e6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

//--- empty-concat.mlir

module {
  talos.sv.symbol.definition @e0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 100 : i64}> {
  }
  talos.sv.symbol.root @e1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 101 : i64}> {
    talos.sv.symbol.compilation_unit @e2 <{hierarchical_name = "$unit", node_id = 102 : i64}> {
    }
    talos.sv.symbol.instance @e3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 103 : i64, referenced_path = "top", referenced_symbol = @e0.top}> {
      talos.sv.symbol.instance_body @e4.top <{hierarchical_name = "top", name = "top", node_id = 104 : i64}> {
        talos.sv.symbol.variable @e5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 105 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @e6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 106 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @e7 <{hierarchical_name = "top", node_id = 107 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 108 : i64}> {
            talos.sv.assertion.clocking <{node_id = 109 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 110 : i64}> {
                talos.sv.expression.named_value <{node_id = 111 : i64, referenced_path = "top.clk", referenced_symbol = @e1.$root::@e3.top::@e4.top::@e5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              // The ##1 concatenation can match empty because both operands
              // can match empty (IEEE 1800-2023 F.5.2, lrm-2023.txt:80908).
              // A sequence property excludes such an operand (16.12.2,
              // 28849–28851), even when lowered by the property automaton.
              talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 114 : i64}> {
                talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 112 : i64, repetition_is_unbounded = false, repetition_kind = 0 : i32, repetition_max = 1 : i64, repetition_min = 0 : i64}> {
                  talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "top.a", referenced_symbol = @e1.$root::@e3.top::@e4.top::@e6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 115 : i64, repetition_is_unbounded = false, repetition_kind = 0 : i32, repetition_max = 1 : i64, repetition_min = 0 : i64}> {
                  talos.sv.expression.named_value <{node_id = 116 : i64, referenced_path = "top.a", referenced_symbol = @e1.$root::@e3.top::@e4.top::@e6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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

//--- unbounded-zero-repetition.mlir

module {
  talos.sv.symbol.definition @u0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 200 : i64}> {
  }
  talos.sv.symbol.root @u1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 201 : i64}> {
    talos.sv.symbol.compilation_unit @u2 <{hierarchical_name = "$unit", node_id = 202 : i64}> {
    }
    talos.sv.symbol.instance @u3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 203 : i64, referenced_path = "top", referenced_symbol = @u0.top}> {
      talos.sv.symbol.instance_body @u4.top <{hierarchical_name = "top", name = "top", node_id = 204 : i64}> {
        talos.sv.symbol.variable @u5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 205 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @u6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 206 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @u7 <{hierarchical_name = "top", node_id = 207 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 208 : i64}> {
            talos.sv.assertion.clocking <{node_id = 209 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 210 : i64}> {
                talos.sv.expression.named_value <{node_id = 211 : i64, referenced_path = "top.clk", referenced_symbol = @u1.$root::@u3.top::@u4.top::@u5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 212 : i64, repetition_is_unbounded = true, repetition_kind = 0 : i32, repetition_min = 0 : i64}> {
                talos.sv.expression.named_value <{node_id = 213 : i64, referenced_path = "top.a", referenced_symbol = @u1.$root::@u3.top::@u4.top::@u6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

//--- nonconsecutive.mlir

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
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              // Nonconsecutive repetition can keep matching over trailing
              // false ticks before the following term (IEEE 1800-2023
              // 16.9.2, lrm-2023.txt:26771–26792).
              talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 2 : i64, min = 2 : i64}], node_id = 12 : i64}> {
                talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 13 : i64, repetition_is_unbounded = false, repetition_kind = 1 : i32, repetition_max = 3 : i64, repetition_min = 1 : i64}> {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 15 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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

//--- always.mlir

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
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.unary <{has_range = false, node_id = 12 : i64, operator_kind = 3 : i32, range_is_unbounded = false}> {
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 13 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 14 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 16 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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

//--- until.mlir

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
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.binary <{node_id = 12 : i64, operator_kind = 6 : i32}> {
                talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 13 : i64, repetition_is_unbounded = false, repetition_kind = 0 : i32, repetition_max = 2 : i64, repetition_min = 2 : i64}> {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 15 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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
