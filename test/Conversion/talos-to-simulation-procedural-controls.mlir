// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.simulation_procedural_controls <{definition_kind = 0 : i32, hierarchical_name = "simulation_procedural_controls", name = "simulation_procedural_controls", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.simulation_procedural_controls <{hierarchical_name = "simulation_procedural_controls", is_uninstantiated = false, name = "simulation_procedural_controls", node_id = 3 : i64, referenced_path = "simulation_procedural_controls", referenced_symbol = @s0.simulation_procedural_controls}> {
      talos.sv.symbol.instance_body @s4.simulation_procedural_controls <{hierarchical_name = "simulation_procedural_controls", name = "simulation_procedural_controls", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "simulation_procedural_controls.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.enable <{hierarchical_name = "simulation_procedural_controls.enable", lifetime = 1 : i32, name = "enable", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.lhs <{hierarchical_name = "simulation_procedural_controls.lhs", lifetime = 1 : i32, name = "lhs", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s8.rhs <{hierarchical_name = "simulation_procedural_controls.rhs", lifetime = 1 : i32, name = "rhs", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s9.count <{hierarchical_name = "simulation_procedural_controls.count", lifetime = 1 : i32, name = "count", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "simulation_procedural_controls", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 11 : i64}> {
            talos.sv.statement.list <{node_id = 12 : i64}> {
              talos.sv.statement.timed <{node_id = 13 : i64}> {
                talos.sv.timing.one_step_delay <{node_id = 14 : i64}> {
                }
                talos.sv.statement.empty <{node_id = 15 : i64}> {
                }
              }
              talos.sv.statement.wait <{node_id = 16 : i64}> {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "simulation_procedural_controls.enable", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s6.enable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "simulation_procedural_controls.lhs", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s7.lhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "simulation_procedural_controls.rhs", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s8.rhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
              talos.sv.statement.repeat_loop <{node_id = 22 : i64}> {
                talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "simulation_procedural_controls.count", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s9.count, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
                talos.sv.statement.timed <{node_id = 24 : i64}> {
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 25 : i64}> {
                    talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "simulation_procedural_controls.clk", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "simulation_procedural_controls.lhs", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s7.lhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                      talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "simulation_procedural_controls.rhs", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s8.rhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.repeat_loop <{node_id = 31 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "3", node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
                talos.sv.statement.block <{node_id = 33 : i64}> {
                  talos.sv.statement.list <{node_id = 34 : i64}> {
                    talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
                      talos.sv.expression.unary_op <{node_id = 36 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "simulation_procedural_controls.count", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s9.count, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        }
                      }
                    }
                    talos.sv.statement.continue <{node_id = 38 : i64}> {
                    }
                    talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
                      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 40 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "simulation_procedural_controls.count", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s9.count, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                        }
                        talos.sv.expression.binary_op <{node_id = 42 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                          talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "simulation_procedural_controls.count", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s9.count, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                          }
                          talos.sv.expression.integer_literal <{constant_value = "100", node_id = 44 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                          }
                        }
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 45 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 46 : i64}> {
                  talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "simulation_procedural_controls.clk", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                  talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "simulation_procedural_controls.enable", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s6.enable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 49 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 50 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "simulation_procedural_controls.lhs", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s7.lhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                    talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "simulation_procedural_controls.rhs", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s8.rhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 53 : i64}> {
                talos.sv.timing.implicit_event <{node_id = 54 : i64}> {
                }
                talos.sv.statement.expression_statement <{node_id = 55 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 56 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "simulation_procedural_controls.lhs", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s7.lhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                    talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "simulation_procedural_controls.rhs", referenced_symbol = @s1.$root::@s3.simulation_procedural_controls::@s4.simulation_procedural_controls::@s8.rhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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

// #1step is one design-precision tick.
// CHECK: simulation.time.constant 1
// CHECK: simulation.suspend.delay

// `wait` tests its condition, waits for a change while it is false and tests it
// again when the process runs.
// CHECK: ^[[TEST:bb[0-9]+]]:{{.*}} 2 preds
// CHECK: simulation.logic.is_true
// CHECK: cf.cond_br
// CHECK: simulation.suspend.change %{{.*}} to ^[[TEST]] {{.*}}schedule.condition_wait

// A dynamic repeated event carries its encounter-time count across resumes.
// CHECK: arith.cmpi sgt
// CHECK: simulation.suspend.edge posedge
// CHECK: arith.subi
// A repeat-loop continue verifies with the current count passed to the
// decrement block.
// CHECK: cf.br ^{{.*}}(%{{.*}} : i64)

// `iff` is sampled atomically with the primary event occurrence.
// CHECK: simulation.suspend.edge_iff posedge

// @* derives sensitivity from reads in its controlled statement.
// CHECK: simulation.suspend.change
// CHECK-NOT: talos.sv.
