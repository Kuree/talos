// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// IEEE 1800-2017 18.17.1 requires every weight of the selected production to
// be evaluated once before a rule is chosen. A zero total selects no rule;
// otherwise selection is proportional to the cumulative weights. Production
// arguments are activation-local automatic variables (18.17.7).

!int = !talos.integral<32, true, false, 31 : 0, int>

module {
  simulation.design @randsequence {
    simulation.code_unit.decl 1 in 0 initial hierarchy "test.randsequence"
    simulation.code_unit.decl 2 in 0 initial hierarchy "test.controls"
    simulation.code_unit.decl 3 in 0 initial hierarchy "test.single_weight"
    simulation.code_unit.decl 4 in 0 initial hierarchy "test.rand_join"
    simulation.scope.decl 0

    // CHECK-LABEL: simulation.func @weighted
    simulation.func @weighted(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{
          entry_kind = 1 : i32,
          code_unit_id = 1 : i64
        }> attributes {
          simulation.bindings = []
        } {
      talos.sv.statement.rand_sequence <{
        node_id = 1 : i64
      }> attributes {
        first_production = @main, first_production_path = "main",
        has_first_production = true,
        production_count = 2 : i64
      } {
        talos.sv.rand_seq.frozen_production <{
          argument_count = 0 : i64, formal_arguments = [], node_id = 2 : i64,
          referenced_path = "main", referenced_symbol = @main,
          rule_count = 2 : i64,
          rule_has_rand_join_expressions = array<i64: 0, 0>,
          rule_has_weight_code_blocks = array<i64: 0, 0>,
          rule_has_weights = array<i64: 1, 1>,
          rule_is_rand_join = array<i64: 0, 0>,
          rule_item_counts = array<i64: 1, 1>,
          rule_variables = [[], []]
        }> attributes {
          semantic_type = !talos.void
        } {
          talos.sv.expression.integer_literal <{
            constant_value = "2", node_id = 3 : i64,
            semantic_type = !int
          }> attributes {
            is_signed = true
          } {
          }
          talos.sv.rand_seq.item <{
            node_id = 4 : i64
          }> attributes {
            argument_count = 1 : i64, has_target = true,
            target = @leaf, target_path = "leaf"
          } {
            talos.sv.expression.integer_literal <{
              constant_value = "7", node_id = 5 : i64,
              semantic_type = !int
            }> attributes {
              is_signed = true
            } {
            }
          }
          talos.sv.expression.integer_literal <{
            constant_value = "3", node_id = 6 : i64,
            semantic_type = !int
          }> attributes {
            is_signed = true
          } {
          }
          talos.sv.rand_seq.item <{
            node_id = 7 : i64
          }> attributes {
            argument_count = 1 : i64, has_target = true,
            target = @leaf, target_path = "leaf"
          } {
            talos.sv.expression.integer_literal <{
              constant_value = "11", node_id = 8 : i64,
              semantic_type = !int
            }> attributes {
              is_signed = true
            } {
            }
          }
        }
        talos.sv.rand_seq.frozen_production <{
          argument_count = 1 : i64,
          formal_arguments = [{default_operand_count = 0 : i64,
              direction = 0 : i32, referenced_path = "leaf.value",
              semantic_type = !int}],
          node_id = 9 : i64, referenced_path = "leaf",
          referenced_symbol = @leaf, rule_count = 1 : i64,
          rule_has_rand_join_expressions = array<i64: 0>,
          rule_has_weight_code_blocks = array<i64: 0>,
          rule_has_weights = array<i64: 0>,
          rule_is_rand_join = array<i64: 0>,
          rule_item_counts = array<i64: 1>, rule_variables = [[]]
        }> attributes {
          semantic_type = !talos.void
        } {
          talos.sv.rand_seq.code_block <{
            node_id = 10 : i64
          }> attributes {
            block_path = "leaf"
          } {
            talos.sv.statement.expression_statement <{
                node_id = 11 : i64}> {
              talos.sv.expression.named_value <{
                node_id = 12 : i64,
                referenced_path = "leaf.value",
                referenced_symbol = @value, semantic_type = !int
              }> attributes {
                is_signed = true
              } {
              }
            }
          }
        }
      }
      simulation.return
    }

    simulation.func @controls(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{
          entry_kind = 1 : i32,
          code_unit_id = 2 : i64
        }> attributes {
          simulation.bindings = []
        } {
      talos.sv.statement.rand_sequence <{
        node_id = 20 : i64
      }> attributes {
        first_production = @control_main,
        production_count = 2 : i64
      } {
        talos.sv.rand_seq.frozen_production <{
          argument_count = 0 : i64, formal_arguments = [], node_id = 21 : i64,
          referenced_path = "control_main",
          referenced_symbol = @control_main, rule_count = 1 : i64,
          rule_has_rand_join_expressions = array<i64: 0>,
          rule_has_weight_code_blocks = array<i64: 0>,
          rule_has_weights = array<i64: 0>,
          rule_is_rand_join = array<i64: 0>,
          rule_item_counts = array<i64: 4>, rule_variables = [[]]
        }> attributes {
          semantic_type = !talos.void
        } {
          talos.sv.rand_seq.if_else <{
            node_id = 22 : i64
          }> attributes {
            has_else = true
          } {
            talos.sv.expression.integer_literal <{
              constant_value = "1", node_id = 23 : i64,
              semantic_type = !int
            }> attributes {
              is_signed = true
            } {
            }
            talos.sv.rand_seq.item <{
              node_id = 24 : i64
            }> attributes {
              argument_count = 0 : i64,
              target = @control_leaf
            } {
            }
            talos.sv.rand_seq.item <{
              node_id = 25 : i64
            }> attributes {
              argument_count = 0 : i64,
              target = @control_leaf
            } {
            }
          }
          talos.sv.rand_seq.case <{
            node_id = 26 : i64
          }> attributes {
            has_default = true, item_count = 1 : i64,
            item_expression_counts = array<i64: 1>
          } {
            talos.sv.expression.integer_literal <{
              constant_value = "1", node_id = 27 : i64,
              semantic_type = !int
            }> attributes {
              is_signed = true
            } {
            }
            talos.sv.expression.integer_literal <{
              constant_value = "1", node_id = 28 : i64,
              semantic_type = !int
            }> attributes {
              is_signed = true
            } {
            }
            talos.sv.rand_seq.item <{
              node_id = 29 : i64
            }> attributes {
              argument_count = 0 : i64,
              target = @control_leaf
            } {
            }
            talos.sv.rand_seq.item <{
              node_id = 30 : i64
            }> attributes {
              argument_count = 0 : i64,
              target = @control_leaf
            } {
            }
          }
          talos.sv.rand_seq.repeat <{node_id = 31 : i64}> {
            talos.sv.expression.integer_literal <{
              constant_value = "2", node_id = 32 : i64,
              semantic_type = !int
            }> attributes {
              is_signed = true
            } {
            }
            talos.sv.rand_seq.item <{
              node_id = 33 : i64
            }> attributes {
              argument_count = 0 : i64,
              target = @control_leaf
            } {
            }
          }
          talos.sv.rand_seq.code_block <{node_id = 34 : i64}> {
            talos.sv.statement.break <{node_id = 35 : i64}> {
            }
          }
        }
        talos.sv.rand_seq.frozen_production <{
          argument_count = 0 : i64, formal_arguments = [], node_id = 36 : i64,
          referenced_path = "control_leaf",
          referenced_symbol = @control_leaf, rule_count = 1 : i64,
          rule_has_rand_join_expressions = array<i64: 0>,
          rule_has_weight_code_blocks = array<i64: 0>,
          rule_has_weights = array<i64: 0>,
          rule_is_rand_join = array<i64: 0>,
          rule_item_counts = array<i64: 1>, rule_variables = [[]]
        }> attributes {
          semantic_type = !talos.void
        } {
          talos.sv.rand_seq.code_block <{node_id = 37 : i64}> {
            talos.sv.statement.return <{node_id = 38 : i64}> {
            }
          }
        }
      }
      simulation.return
    }

    simulation.func @single_weight(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{
          entry_kind = 1 : i32,
          code_unit_id = 3 : i64
        }> attributes {
          simulation.bindings = []
        } {
      talos.sv.statement.rand_sequence <{
        node_id = 40 : i64
      }> attributes {
        first_production = @single,
        production_count = 2 : i64
      } {
        talos.sv.rand_seq.frozen_production <{
          argument_count = 0 : i64, formal_arguments = [], node_id = 41 : i64,
          referenced_path = "single", referenced_symbol = @single,
          rule_count = 1 : i64,
          rule_has_rand_join_expressions = array<i64: 0>,
          rule_has_weight_code_blocks = array<i64: 0>,
          rule_has_weights = array<i64: 1>,
          rule_is_rand_join = array<i64: 0>,
          rule_item_counts = array<i64: 0>, rule_variables = [[]]
        }> attributes {
          semantic_type = !talos.void
        } {
          talos.sv.expression.integer_literal <{
            constant_value = "1", node_id = 42 : i64,
            semantic_type = !int
          }> attributes {
            is_signed = true
          } {
          }
        }
        talos.sv.rand_seq.frozen_production <{
          argument_count = 0 : i64, formal_arguments = [], node_id = 43 : i64,
          referenced_path = "dead", referenced_symbol = @dead,
          rule_count = 1 : i64,
          rule_has_rand_join_expressions = array<i64: 0>,
          rule_has_weight_code_blocks = array<i64: 0>,
          rule_has_weights = array<i64: 0>,
          rule_is_rand_join = array<i64: 0>,
          rule_item_counts = array<i64: 1>, rule_variables = [[]]
        }> attributes {
          semantic_type = !talos.void
        } {
          talos.sv.rand_seq.item <{
            node_id = 44 : i64
          }> attributes {
            argument_count = 0 : i64,
            target = @dead
          } {
          }
        }
      }
      simulation.return
    }

    simulation.func @rand_join(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{
          entry_kind = 1 : i32,
          code_unit_id = 4 : i64
        }> attributes {
          simulation.bindings = []
        } {
      talos.sv.statement.rand_sequence <{
        node_id = 50 : i64
      }> attributes {
        first_production = @join_main,
        production_count = 3 : i64
      } {
        talos.sv.rand_seq.frozen_production <{
          argument_count = 0 : i64, formal_arguments = [], node_id = 51 : i64,
          referenced_path = "join_main", referenced_symbol = @join_main,
          rule_count = 1 : i64,
          rule_has_rand_join_expressions = array<i64: 1>,
          rule_has_weight_code_blocks = array<i64: 0>,
          rule_has_weights = array<i64: 0>,
          rule_is_rand_join = array<i64: 1>,
          rule_item_counts = array<i64: 2>, rule_variables = [[]]
        }> attributes {
          semantic_type = !talos.void
        } {
          talos.sv.expression.real_literal <{
              constant_value = "0.5", node_id = 52 : i64,
              semantic_type = !talos.real}> {
          }
          talos.sv.rand_seq.item <{
            node_id = 53 : i64
          }> attributes {
            argument_count = 0 : i64,
            target = @left
          } {
          }
          talos.sv.rand_seq.item <{
            node_id = 54 : i64
          }> attributes {
            argument_count = 0 : i64,
            target = @right
          } {
          }
        }
        talos.sv.rand_seq.frozen_production <{
          argument_count = 0 : i64, formal_arguments = [], node_id = 55 : i64,
          referenced_path = "left", referenced_symbol = @left,
          rule_count = 1 : i64,
          rule_has_rand_join_expressions = array<i64: 0>,
          rule_has_weight_code_blocks = array<i64: 0>,
          rule_has_weights = array<i64: 0>,
          rule_is_rand_join = array<i64: 0>,
          rule_item_counts = array<i64: 1>, rule_variables = [[]]
        }> attributes {
          semantic_type = !talos.void
        } {
          talos.sv.rand_seq.code_block <{node_id = 56 : i64}> {
            talos.sv.statement.expression_statement <{
                node_id = 57 : i64}> {
              talos.sv.expression.integer_literal <{
                constant_value = "1", node_id = 58 : i64,
                semantic_type = !int
              }> attributes {
                is_signed = true
              } {
              }
            }
          }
        }
        talos.sv.rand_seq.frozen_production <{
          argument_count = 0 : i64, formal_arguments = [], node_id = 59 : i64,
          referenced_path = "right", referenced_symbol = @right,
          rule_count = 1 : i64,
          rule_has_rand_join_expressions = array<i64: 0>,
          rule_has_weight_code_blocks = array<i64: 0>,
          rule_has_weights = array<i64: 0>,
          rule_is_rand_join = array<i64: 0>,
          rule_item_counts = array<i64: 1>, rule_variables = [[]]
        }> attributes {
          semantic_type = !talos.void
        } {
          talos.sv.rand_seq.code_block <{node_id = 60 : i64}> {
            talos.sv.statement.expression_statement <{
                node_id = 61 : i64}> {
              talos.sv.expression.integer_literal <{
                constant_value = "2", node_id = 62 : i64,
                semantic_type = !int
              }> attributes {
                is_signed = true
              } {
              }
            }
          }
        }
      }
      simulation.return
    }
  }
}

// Both signed weights are checked before they are accumulated. The total's
// compile-time width includes enough carry bits for all alternatives.
// CHECK: %[[ZERO:.*]] = arith.constant 0 : i64
// CHECK: arith.cmpi slt, %{{.*}}, %[[ZERO]]
// CHECK: arith.addi
// CHECK: arith.cmpi slt, %{{.*}}, %[[ZERO]]
// CHECK: %[[TOTAL:.*]] = arith.addi

// A zero total bypasses rule selection; a nonzero total uses the process RNG.
// CHECK: %[[ANY:.*]] = arith.cmpi ne, %[[TOTAL]], %[[ZERO]]
// CHECK: cf.cond_br %[[ANY]], ^[[SELECT:[^ ,]*]], ^[[EXIT:[^ ,]*]]
// CHECK: ^[[SELECT]]:
// CHECK: %[[DRAW:.*]] = simulation.random.bounded %arg0, %[[TOTAL]]
// CHECK: arith.cmpi ult, %[[DRAW]],

// Each selected call allocates a fresh reference for the production formal.
// CHECK: %[[ARG0:.*]] = simulation.ref.alloc
// CHECK-NEXT: simulation.ref.load %[[ARG0]]
// CHECK: %[[ARG1:.*]] = simulation.ref.alloc
// CHECK-NEXT: simulation.ref.load %[[ARG1]]

// IEEE 1800-2017 18.17.2-.6 control productions lower to ordinary CFG. The
// selector/count are evaluated before their branches, production return joins
// only the current production, and break targets the whole randsequence.
// CHECK-LABEL: simulation.func @controls
// CHECK: arith.cmpi ne
// CHECK: cf.cond_br
// CHECK: arith.cmpi eq
// CHECK: cf.cond_br
// CHECK: ^{{.*}}(%[[INDEX:.*]]: i64):
// CHECK: arith.cmpi ult, %[[INDEX]],
// CHECK: cf.cond_br
// CHECK-NOT: talos.sv.rand_seq

// A sole explicit weight is evaluated when its production is selected, but
// 18.17.1 says a weight is meaningful only for alternative production lists.
// It therefore neither gates the sole rule nor consumes the process RNG.
// An unreachable recursive production does not impose an execution requirement
// on the selected top-level production.
// CHECK-LABEL: simulation.func @single_weight
// CHECK: arith.cmpi slt
// CHECK-NOT: arith.addi
// CHECK-NOT: simulation.random.bounded

// Rand join interleaves the operands' items while preserving each
// operand's order. The bias is evaluated and range-checked first. After every
// operand's prologue, a scheduler weighs the operands with steps left by
// their remaining lengths and the bias, then runs the chosen operand's next
// step through a switch.
// CHECK-LABEL: simulation.func @rand_join
// CHECK: arith.cmpf oge
// CHECK: arith.cmpf ole
// CHECK: cf.cond_br
// CHECK: arith.cmpi sgt
// CHECK: arith.divf
// CHECK: simulation.random.bounded %arg0,
// CHECK: arith.cmpf olt
// CHECK: cf.switch
