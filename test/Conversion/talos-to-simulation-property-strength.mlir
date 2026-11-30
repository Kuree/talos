// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' -o %t.threaded
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' --mlir-disable-threading -o %t.serial
// RUN: diff %t.threaded %t.serial

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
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

        // Every live a ##2 b attempt fails at end of simulation under strong.
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 11 : i64}> {
            talos.sv.assertion.clocking <{node_id = 12 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 13 : i64}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.strong_weak <{node_id = 15 : i64, strength = 0 : i32}> {
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 2 : i64, min = 2 : i64}], node_id = 16 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 19 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 22 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "strong-pass", node_id = 23 : i64, semantic_type = !talos.ranged_packed_array<87 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 25 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "strong-fail", node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<87 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
          }
        }

        // The same incomplete attempts succeed vacuously under weak. The
        // final closure must select the pass action, never the fail action.
        talos.sv.symbol.procedural_block @s30 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 31 : i64}> {
            talos.sv.assertion.clocking <{node_id = 32 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 33 : i64}> {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.strong_weak <{node_id = 35 : i64, strength = 1 : i32}> {
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 2 : i64, min = 2 : i64}], node_id = 36 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 37 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 39 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 42 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "weak-pass", node_id = 43 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 45 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.string_literal <{constant_value = "weak-fail", node_id = 46 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// The strong final callback is a phase-final Reactive process containing only
// the fail action. Its coordinator reads the shared live-attempt bitset and
// dispatches once for each of ages two and one, oldest first.
// CHECK: function = @unit_0.$concurrent_eos.11.strong, block = 0, region = active
// CHECK: function = @unit_0.$concurrent_eos_report.11.strong, block = 0, region = reactive
// CHECK: function = @unit_1.$concurrent_eos.31.weak, block = 0, region = active
// CHECK: function = @unit_1.$concurrent_eos_report.31.weak, block = 0, region = reactive
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_eos_report.11.strong(
// CHECK-SAME: entry_kind = 13 : i32
// CHECK-SAME: home_region = 10 : i32
// CHECK-SAME: simulation.concurrent_eos_report
// CHECK: simulation.bytes.constant "strong-fail"
// CHECK-NOT: simulation.bytes.constant "strong-pass"
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_eos.11.strong(
// CHECK-SAME: entry_kind = 2 : i32
// CHECK-SAME: home_region = 2 : i32
// CHECK-SAME: schedule.concurrent_eos_coordinator
// CHECK: arith.constant 4 : i64
// CHECK: arith.constant 2 : i64
// CHECK: simulation.ref.load
// CHECK: simulation.spawn @unit_0.$concurrent_eos_report.11.strong
// CHECK: simulation.spawn @unit_0.$concurrent_eos_report.11.strong
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.end_of_simulation_strength = "strong"
// CHECK-SAME: simulation.strong_weak_monitor
// CHECK: simulation.ref.alloc
// CHECK: simulation.spawn @unit_0.$concurrent_eos.11.strong

// Weak finalization mirrors the same two live bits but selects only the pass
// action. IEEE 16.14.8(c) classifies weak(sequence) as nonvacuous.
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_eos_report.31.weak(
// CHECK-SAME: entry_kind = 13 : i32
// CHECK-SAME: home_region = 10 : i32
// CHECK: simulation.bytes.constant "weak-pass"
// CHECK-NOT: simulation.bytes.constant "weak-fail"
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_eos.31.weak(
// CHECK-SAME: entry_kind = 2 : i32
// CHECK-SAME: home_region = 2 : i32
// CHECK-SAME: schedule.concurrent_eos_coordinator
// CHECK: simulation.spawn @unit_1.$concurrent_eos_report.31.weak
// CHECK: simulation.spawn @unit_1.$concurrent_eos_report.31.weak
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.end_of_simulation_strength = "weak"
// CHECK-SAME: simulation.strong_weak_monitor
// CHECK: simulation.spawn @unit_1.$concurrent_eos.31.weak
