// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' | FileCheck %s --check-prefix=SSA
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' --mlir-print-ir-after=schedule-localize-private-eval-storage -o /dev/null 2>&1 | FileCheck %s --check-prefix=LOCAL

// Exercise the complete production pipeline, without appending SROA/mem2reg.
// Source: always_comb begin out = in; out = out + 8'd1; end
// An initial process observes out after changing in. Its reads make out shared,
// and no event watcher observes out's intermediate blocking assignment.
// Local loads retain statement order (LRM 4.6/10.4.1); the final value is written
// back before the synchronous evaluator returns (4.7).
// LOCAL-LABEL: simulation.func private @unit_0.__talos_eval_body_
// LOCAL: %[[SLOT:.*]] = simulation.ref.alloc
// LOCAL: simulation.ref.store %{{.*}} to %[[SLOT]]
// LOCAL: simulation.ref.store %{{.*}} to %[[SLOT]]
// LOCAL: %[[FINAL:.*]] = simulation.ref.load %[[SLOT]]
// LOCAL: simulation.ref.store %[[FINAL]] to %arg2
// LOCAL: simulation.return
// SSA-LABEL: simulation.func private @unit_0.__talos_eval_body_
// SSA-NOT: simulation.ref.alloc
// SSA: %[[INPUT:.*]] = simulation.ref.load %arg1
// SSA-NOT: simulation.ref.load
// SSA: simulation.logic.binary add
// SSA: simulation.ref.store %{{.*}} to %arg2
// SSA-NOT: simulation.ref.store
// SSA: simulation.return

module attributes {schedule.native_scheduler = 3 : i32, coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.in <{hierarchical_name = "top.in", lifetime = 1 : i32, name = "in", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s6.out <{hierarchical_name = "top.out", lifetime = 1 : i32, name = "out", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.list <{node_id = 9 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.out", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.out, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.in", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.in, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.out", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.out, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.binary_op <{node_id = 17 : i64, operator_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.out", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.out, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "8'd1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "8'd1", node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 21 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 22 : i64}> {
            talos.sv.statement.list <{node_id = 23 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.in", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.in, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 27 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "8'd3", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "8'd3", node_id = 28 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 29 : i64}> {
                talos.sv.timing.delay <{node_id = 30 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 33 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "%d", node_id = 34 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.out", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.out, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 36 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.in", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.in, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 39 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "8'd7", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "8'd7", node_id = 40 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 41 : i64}> {
                talos.sv.timing.delay <{node_id = 42 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 43 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 45 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "%d", node_id = 46 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.out", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.out, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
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
