// RUN: talos-opt %s --split-input-file --talos-sim-prepare-inventory -mlir-print-debuginfo -o %t.inventory.mlir
// RUN: FileCheck %s < %t.inventory.mlir
// RUN: talos-opt %s --split-input-file --talos-sim-prepare -o %t.pipeline.mlir
// RUN: talos-opt %t.inventory.mlir --split-input-file --talos-sim-prepare-design | diff %t.pipeline.mlir -

// talos-sim-prepare-inventory alone. What it decides is on the semantic
// operations, and what it sets aside during the pass is back in place: its
// output is ordinary IR. The last RUN line checks that talos-sim-prepare-design
// prepares that IR, printed and parsed again, as the pipeline does (printed
// with its locations, which the design pass copies into the design).

// The assertion declaration bodies and the primitive authored delays are out
// of the module during the pass. At its end each delay is back in its owner,
// and the bodies are at the end of the module, in their order.

// CHECK-NOT: talos.sv.source.assertion_body
// CHECK: talos.sv.symbol.root @root
// CHECK: talos.sv.symbol.primitive_instance @g
// CHECK-NOT: talos.sv.symbol.
// CHECK: talos.sv.timing.delay {{.*}}vpi_primitive_authored_delay
// CHECK: talos.sv.source.assertion_body <{declaration = @root::@top::@body::@first,
// CHECK: talos.sv.source.assertion_body <{declaration = @root::@top::@body::@second,
module {
  talos.sv.source.assertion_body <{declaration = @root::@top::@body::@first, node_id = 100 : i64}> {
    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 101 : i64, repetition_is_unbounded = false}> {
      talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "top.first.x", referenced_symbol = @root::@top::@body::@first::@x, semantic_type = !talos.untyped}> {
      }
    }
  }
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.primitive_instance @g <{delay_fs = array<i64: 2000000>, hierarchical_name = "top.g", name = "g", node_id = 6 : i64}> attributes {primitive_name = "buf", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_primitive_delay_fs = array<i64: 2000000>} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.empty_argument <{node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
          talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.timing.delay <{node_id = 11 : i64}> attributes {vpi_primitive_authored_delay} {
            talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
        }
        talos.sv.symbol.sequence @first <{has_default_instance = false, hierarchical_name = "top.first", name = "first", node_id = 13 : i64, port_count = 1 : i64, port_paths = ["top.first.x"], port_symbols = [@root::@top::@body::@first::@x]}> {
          talos.sv.symbol.assertion_port @x <{has_default_value = false, hierarchical_name = "top.first.x", is_local_variable = false, name = "x", node_id = 14 : i64, semantic_type = !talos.untyped}> {
          }
        }
        talos.sv.symbol.sequence @second <{has_default_instance = false, hierarchical_name = "top.second", name = "second", node_id = 15 : i64, port_count = 1 : i64, port_paths = ["top.second.x"], port_symbols = [@root::@top::@body::@second::@x]}> {
          talos.sv.symbol.assertion_port @x <{has_default_value = false, hierarchical_name = "top.second.x", is_local_variable = false, name = "x", node_id = 16 : i64, semantic_type = !talos.untyped}> {
          }
        }
      }
    }
  }
  talos.sv.source.assertion_body <{declaration = @root::@top::@body::@second, node_id = 103 : i64}> {
    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 104 : i64, repetition_is_unbounded = false}> {
      talos.sv.expression.named_value <{node_id = 105 : i64, referenced_path = "top.second.x", referenced_symbol = @root::@top::@body::@second::@x, semantic_type = !talos.untyped}> {
      }
    }
  }
}

// -----

// IEEE 1800-2023 16.13.5: matched stores the end point of its source sequence
// until the next tick of the destination clock. The pass records both in two
// processes; the use, its two record calls and both processes carry one
// tracker number, from which the design pass counts the trackers.

// CHECK-LABEL: talos.sv.symbol.procedural_block @cover
// CHECK: talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "matched"{{.*}}simulation.matched_tracker = 0
// CHECK: talos.sv.symbol.procedural_block @{{[^ ]+}} {{.*}}simulation.matched_tracker = 0
// CHECK: talos.sv.timing.signal_event <{edge_kind = 1 : i32
// CHECK: talos.sv.expression.named_value <{{.*}}referenced_path = "top.clk"
// CHECK: talos.sv.expression.call {{.*}}callee_name = "$talos_matched_tick"{{.*}}simulation.matched_tracker = 0
// CHECK: talos.sv.symbol.procedural_block @{{[^ ]+}} {{.*}}simulation.matched_tracker = 0
// CHECK: talos.sv.timing.signal_event <{edge_kind = 0 : i32
// CHECK: talos.sv.expression.assertion_instance <{{.*}}referenced_symbol = @root::@top::@body::@src,
// CHECK: talos.sv.expression.call {{.*}}callee_name = "$talos_matched_source"{{.*}}simulation.matched_tracker = 0
module {
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @clk <{hierarchical_name = "top.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @fast <{hierarchical_name = "top.fast", is_implicit = false, name = "fast", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.sequence @src <{has_default_instance = false, hierarchical_name = "top.src", name = "src", node_id = 7 : i64, port_count = 1 : i64, port_paths = ["top.src.x"], port_symbols = [@root::@top::@body::@src::@x]}> {
          talos.sv.symbol.assertion_port @x <{has_default_value = false, hierarchical_name = "top.src.x", is_local_variable = false, name = "x", node_id = 8 : i64, semantic_type = !talos.untyped}> {
          }
        }
        // cover property (@(posedge clk) src(a).matched);
        talos.sv.symbol.procedural_block @cover <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 10 : i64}> {
            talos.sv.assertion.clocking <{node_id = 11 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 12 : i64}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.clk", referenced_symbol = @root::@top::@body::@clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 14 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "matched", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 15 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @root::@top::@body}> {
                  talos.sv.expression.assertion_instance <{argument_count = 1 : i64, argument_formal_paths = ["top.src.x"], argument_formal_symbols = [@root::@top::@body::@src::@x], argument_kinds = array<i64: 0>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 16 : i64, referenced_path = "top.src", referenced_symbol = @root::@top::@body::@src, semantic_type = !talos.sequence}> {
                    talos.sv.assertion.clocking <{node_id = 17 : i64}> {
                      talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 18 : i64}> {
                        talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.fast", referenced_symbol = @root::@top::@body::@fast, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                        }
                      }
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 20 : i64, repetition_is_unbounded = false}> {
                        talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                        }
                      }
                    }
                    talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 23 : i64}> {
            }
          }
        }
      }
    }
  }
}

// -----

// IEEE 1800-2023 31.9.1: delayed data and reference signals declared in a
// timing check are the delayed copies of its signals. The pass drives each
// from the copy of its source and names the source on the driver.

// CHECK-LABEL: talos.sv.symbol.system_timing_check @check
// CHECK: talos.sv.symbol.continuous_assign @{{[^ ]+}} {{.*}}simulation.delayed_signal_source = "top.d"
// CHECK: talos.sv.symbol.continuous_assign @{{[^ ]+}} {{.*}}simulation.delayed_signal_source = "top.clk"
module {
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @clk <{hierarchical_name = "top.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @d <{hierarchical_name = "top.d", is_implicit = false, name = "d", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @dclk <{hierarchical_name = "top.dclk", is_implicit = false, name = "dclk", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @dd <{hierarchical_name = "top.dd", is_implicit = false, name = "dd", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        // $setuphold(posedge clk, d, -1, 2, , , , dclk, dd);
        talos.sv.symbol.specify_block @specify <{hierarchical_name = "top", node_id = 8 : i64}> {
          talos.sv.symbol.system_timing_check @check <{hierarchical_name = "top", node_id = 9 : i64}> attributes {simulation.basic_timing_check, talos.delayed_signal_args, talos.negative_timing_check, time_precision_fs = 1000 : i64, time_unit_fs = 1000000 : i64, timing_check_arg_condition_children = array<i64: -1, -1, -1, -1, -1, -1, -1, -1, -1>, timing_check_arg_count = 9 : i64, timing_check_arg_edge_descriptors = [[], [], [], [], [], [], [], [], []], timing_check_arg_edges = [1 : i32, 0 : i32, 0 : i32, 0 : i32, 0 : i32, 0 : i32, 0 : i32, 0 : i32, 0 : i32], timing_check_arg_effective_edges = array<i32: 1, 0, 0, 0, 0, 0, 0, 0, 0>, timing_check_arg_expression_children = array<i64: 0, 1, 2, 3, -1, -1, -1, 4, 5>, timing_check_arg_has_condition = array<i64: 0, 0, 0, 0, 0, 0, 0, 0, 0>, timing_check_arg_has_expression = array<i64: 1, 1, 1, 1, 0, 0, 0, 1, 1>, timing_check_arg_is_time = array<i64: 0, 0, 1, 1, 0, 0, 0, 0, 0>, timing_check_arg_time_fs = array<i64: 0, 0, -1000000, 2000000, 0, 0, 0, 0, 0>, timing_check_kind = 3 : i32} {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.clk", referenced_symbol = @root::@top::@body::@clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.d", referenced_symbol = @root::@top::@body::@d, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.unary_op <{node_id = 12 : i64, operator_kind = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {folded_constant = "-1"} {
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
            }
            talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.dclk", referenced_symbol = @root::@top::@body::@dclk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
              talos.sv.expression.empty_argument <{node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
            }
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.dd", referenced_symbol = @root::@top::@body::@dd, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
              talos.sv.expression.empty_argument <{node_id = 20 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
            }
          }
        }
      }
    }
  }
}
