// RUN: talos-opt %s --split-input-file --talos-sim-prepare --verify-diagnostics -o /dev/null

// IEEE 1800-2023 16.8 and 16.12: an elaborated assertion instance binds each
// declared formal exactly once. Malformed bindings and statement identities
// are errors, not silently unreflected objects.

// A property instance binds each declared formal once.
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.property @s8.p <{has_default_instance = false, hierarchical_name = "top.p", name = "p", node_id = 8 : i64, port_count = 2 : i64, port_paths = ["top.p.x", "top.p.y"], port_symbols = [@s1.$root::@s3.top::@s4.top::@s8.p::@s9.x, @s1.$root::@s3.top::@s4.top::@s8.p::@s10.y]}> {
          talos.sv.symbol.assertion_port @s9.x <{has_default_value = false, hierarchical_name = "top.p.x", is_local_variable = false, name = "x", node_id = 9 : i64, semantic_type = !talos.untyped}> {
          }
          talos.sv.symbol.assertion_port @s10.y <{has_default_value = false, hierarchical_name = "top.p.y", is_local_variable = false, name = "y", node_id = 10 : i64, semantic_type = !talos.untyped}> {
          }
        }
        talos.sv.symbol.statement_block @s11.ap <{block_kind = 0 : i32, hierarchical_name = "top.ap", name = "ap", node_id = 20 : i64}> {
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 21 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.ap", block_symbol = @s1.$root::@s3.top::@s4.top::@s11.ap, node_id = 22 : i64}> attributes {simulation.vpi_assertion_label = true} {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 23 : i64}> attributes {simulation.vpi_assertion_clock = 27 : i64, simulation.vpi_assertion_clock_origin = false} {
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 24 : i64, repetition_is_unbounded = false}> {
                // expected-error @+1 {{binds formal @s1.$root::@s3.top::@s4.top::@s8.p::@s9.x twice}}
                talos.sv.expression.assertion_instance <{argument_count = 2 : i64, argument_formal_paths = ["top.p.x", "top.p.x"], argument_formal_symbols = [@s1.$root::@s3.top::@s4.top::@s8.p::@s9.x, @s1.$root::@s3.top::@s4.top::@s8.p::@s9.x], argument_kinds = array<i64: 0, 0>, has_expanded_body = false, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 25 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.p, semantic_type = !talos.property}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 36 : i64}> {
              }
            }
          }
        }
      }
    }
  }
}

// -----

// A property instance binds every declared formal.
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.property @s8.p <{has_default_instance = false, hierarchical_name = "top.p", name = "p", node_id = 8 : i64, port_count = 2 : i64, port_paths = ["top.p.x", "top.p.y"], port_symbols = [@s1.$root::@s3.top::@s4.top::@s8.p::@s9.x, @s1.$root::@s3.top::@s4.top::@s8.p::@s10.y]}> {
          talos.sv.symbol.assertion_port @s9.x <{has_default_value = false, hierarchical_name = "top.p.x", is_local_variable = false, name = "x", node_id = 9 : i64, semantic_type = !talos.untyped}> {
          }
          talos.sv.symbol.assertion_port @s10.y <{has_default_value = false, hierarchical_name = "top.p.y", is_local_variable = false, name = "y", node_id = 10 : i64, semantic_type = !talos.untyped}> {
          }
        }
        talos.sv.symbol.statement_block @s11.ap <{block_kind = 0 : i32, hierarchical_name = "top.ap", name = "ap", node_id = 20 : i64}> {
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 21 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.ap", block_symbol = @s1.$root::@s3.top::@s4.top::@s11.ap, node_id = 22 : i64}> attributes {simulation.vpi_assertion_label = true} {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 23 : i64}> attributes {simulation.vpi_assertion_clock = 27 : i64, simulation.vpi_assertion_clock_origin = false} {
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 24 : i64, repetition_is_unbounded = false}> {
                // expected-error @+1 {{does not bind declared formal @s1.$root::@s3.top::@s4.top::@s8.p::@s10.y}}
                talos.sv.expression.assertion_instance <{argument_count = 2 : i64, argument_formal_paths = ["top.p.x", "top.clk"], argument_formal_symbols = [@s1.$root::@s3.top::@s4.top::@s8.p::@s9.x, @s1.$root::@s3.top::@s4.top::@s5.clk], argument_kinds = array<i64: 0, 0>, has_expanded_body = false, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 25 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.p, semantic_type = !talos.property}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 36 : i64}> {
              }
            }
          }
        }
      }
    }
  }
}

// -----

// A property instance has one actual per declared formal.
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.property @s8.p <{has_default_instance = false, hierarchical_name = "top.p", name = "p", node_id = 8 : i64, port_count = 2 : i64, port_paths = ["top.p.x", "top.p.y"], port_symbols = [@s1.$root::@s3.top::@s4.top::@s8.p::@s9.x, @s1.$root::@s3.top::@s4.top::@s8.p::@s10.y]}> {
          talos.sv.symbol.assertion_port @s9.x <{has_default_value = false, hierarchical_name = "top.p.x", is_local_variable = false, name = "x", node_id = 9 : i64, semantic_type = !talos.untyped}> {
          }
          talos.sv.symbol.assertion_port @s10.y <{has_default_value = false, hierarchical_name = "top.p.y", is_local_variable = false, name = "y", node_id = 10 : i64, semantic_type = !talos.untyped}> {
          }
        }
        talos.sv.symbol.statement_block @s11.ap <{block_kind = 0 : i32, hierarchical_name = "top.ap", name = "ap", node_id = 20 : i64}> {
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 21 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.ap", block_symbol = @s1.$root::@s3.top::@s4.top::@s11.ap, node_id = 22 : i64}> attributes {simulation.vpi_assertion_label = true} {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 23 : i64}> attributes {simulation.vpi_assertion_clock = 27 : i64, simulation.vpi_assertion_clock_origin = false} {
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 24 : i64, repetition_is_unbounded = false}> {
                // expected-error @+1 {{requires one actual per declared formal}}
                talos.sv.expression.assertion_instance <{argument_count = 1 : i64, argument_formal_paths = ["top.p.x"], argument_formal_symbols = [@s1.$root::@s3.top::@s4.top::@s8.p::@s9.x], argument_kinds = array<i64: 0>, has_expanded_body = false, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 25 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.p, semantic_type = !talos.property}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 36 : i64}> {
              }
            }
          }
        }
      }
    }
  }
}

// -----

// A sequence instance binds every declared formal.
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.sequence @s7.s <{has_default_instance = false, hierarchical_name = "top.s", name = "s", node_id = 7 : i64, port_count = 1 : i64, port_paths = ["top.s.x"], port_symbols = [@s1.$root::@s3.top::@s4.top::@s7.s::@s8.x]}> {
          talos.sv.symbol.assertion_port @s8.x <{has_default_value = false, hierarchical_name = "top.s.x", is_local_variable = false, name = "x", node_id = 8 : i64, semantic_type = !talos.untyped}> {
          }
        }
        talos.sv.symbol.statement_block @s9.ap <{block_kind = 0 : i32, hierarchical_name = "top.ap", name = "ap", node_id = 12 : i64}> {
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.ap", block_symbol = @s1.$root::@s3.top::@s4.top::@s9.ap, node_id = 14 : i64}> attributes {simulation.vpi_assertion_label = true} {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 15 : i64}> attributes {simulation.vpi_assertion_clock = 17 : i64, simulation.vpi_assertion_clock_origin = false} {
              talos.sv.assertion.clocking <{node_id = 16 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 17 : i64}> {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 19 : i64, repetition_is_unbounded = false}> {
                  // expected-error @+1 {{does not bind declared formal @s1.$root::@s3.top::@s4.top::@s7.s::@s8.x}}
                  talos.sv.expression.assertion_instance <{argument_count = 1 : i64, argument_formal_paths = ["top.clk"], argument_formal_symbols = [@s1.$root::@s3.top::@s4.top::@s5.clk], argument_kinds = array<i64: 0>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 20 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.s, semantic_type = !talos.sequence}> attributes {is_signed = false} {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 21 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 24 : i64}> {
              }
            }
          }
        }
      }
    }
  }
  talos.sv.source.assertion_body <{declaration = @s1.$root::@s3.top::@s4.top::@s7.s, node_id = 9 : i64}> {
    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 10 : i64, repetition_is_unbounded = false}> {
      talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.s.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.s::@s8.x, semantic_type = !talos.untyped}> attributes {is_signed = false} {
      }
    }
  }
}

// -----

// A statement identity names a statement declaration.
#loc = loc("a.sv":2:6)
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        // expected-error @+1 {{authored VPI attribute statement identity has no statement declaration}}
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {simulation.vpi_statement_id = 99 : i64, hdl_vpi_attributes = [{location = #loc, name = "a", type = !talos.integral<32, true, false, 31 : 0, generic>, value = "1"}]} {
        }
      }
    }
  }
}
