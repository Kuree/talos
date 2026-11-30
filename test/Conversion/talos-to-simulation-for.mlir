// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   | FileCheck %s --implicit-check-not=simulation.static.once

module {
  talos.sv.symbol.definition @s0.simulation_for <{definition_kind = 0 : i32, hierarchical_name = "simulation_for", name = "simulation_for", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.simulation_for <{hierarchical_name = "simulation_for", is_uninstantiated = false, name = "simulation_for", node_id = 3 : i64, referenced_path = "simulation_for", referenced_symbol = @s0.simulation_for}> {
      talos.sv.symbol.instance_body @s4.simulation_for <{hierarchical_name = "simulation_for", name = "simulation_for", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.value <{hierarchical_name = "simulation_for.value", lifetime = 1 : i32, name = "value", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        // Unnamed for-init scopes do not contribute to the hierarchy string.
        // Keep outer storage with the same path as the automatic loop variable
        // below to ensure capture preparation follows the symbol reference.
        talos.sv.symbol.variable @s1000.i <{hierarchical_name = "simulation_for.i", lifetime = 1 : i32, name = "i", node_id = 1000 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.statement_block @s6 <{block_kind = 0 : i32, hierarchical_name = "simulation_for", node_id = 6 : i64}> {
          talos.sv.symbol.variable @s7.i <{hierarchical_name = "simulation_for.i", name = "i", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            talos.sv.expression.integer_literal <{constant_value = "2", node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "simulation_for", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 10 : i64}> {
            talos.sv.statement.block <{node_id = 11 : i64}> {
              talos.sv.statement.list <{node_id = 12 : i64}> {
                talos.sv.statement.variable_declaration <{node_id = 13 : i64, referenced_path = "simulation_for.i", referenced_symbol = @s1.$root::@s3.simulation_for::@s4.simulation_for::@s6::@s7.i}> {
                }
                talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 14 : i64, step_count = 1 : i64}> {
                  talos.sv.expression.binary_op <{node_id = 15 : i64, operator_kind = 16 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                    talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "simulation_for.i", referenced_symbol = @s1.$root::@s3.simulation_for::@s4.simulation_for::@s6::@s7.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "6", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    }
                  }
                  talos.sv.expression.unary_op <{node_id = 18 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "simulation_for.i", referenced_symbol = @s1.$root::@s3.simulation_for::@s4.simulation_for::@s6::@s7.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    }
                  }
                  talos.sv.statement.block <{node_id = 20 : i64}> {
                    talos.sv.statement.list <{node_id = 21 : i64}> {
                      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 22 : i64}> {
                        talos.sv.expression.binary_op <{node_id = 23 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                          talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "simulation_for.i", referenced_symbol = @s1.$root::@s3.simulation_for::@s4.simulation_for::@s6::@s7.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                          }
                          talos.sv.expression.integer_literal <{constant_value = "3", node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                          }
                        }
                        talos.sv.statement.continue <{node_id = 26 : i64}> {
                        }
                      }
                      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 27 : i64}> {
                        talos.sv.expression.binary_op <{node_id = 28 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                          talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "simulation_for.i", referenced_symbol = @s1.$root::@s3.simulation_for::@s4.simulation_for::@s6::@s7.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                          }
                          talos.sv.expression.integer_literal <{constant_value = "5", node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                          }
                        }
                        talos.sv.statement.break <{node_id = 31 : i64}> {
                        }
                      }
                      talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                          talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "simulation_for.value", referenced_symbol = @s1.$root::@s3.simulation_for::@s4.simulation_for::@s5.value, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                          }
                          talos.sv.expression.conversion <{node_id = 35 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                            talos.sv.expression.binary_op <{node_id = 36 : i64, operator_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                              talos.sv.expression.conversion <{node_id = 37 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                                talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "simulation_for.value", referenced_symbol = @s1.$root::@s3.simulation_for::@s4.simulation_for::@s5.value, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                                }
                              }
                              talos.sv.expression.conversion <{node_id = 39 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 40 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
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
    }
  }
}

// CHECK: simulation.func
// CHECK: %[[INITIAL:.*]] = arith.constant 2 : i32
// CHECK: cf.br ^[[LOOP:bb[0-9]+]](%[[INITIAL]] : i32)
// CHECK: ^[[LOOP]](%[[LOCAL:.*]]: i32):
// CHECK: arith.cmpi slt, %[[LOCAL]],
// CHECK: cf.cond_br
// CHECK: arith.addi
// CHECK: cf.br
// CHECK-NOT: talos.sv.
