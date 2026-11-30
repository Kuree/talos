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
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.port @s5.clk <{direction = 0 : i32, hierarchical_name = "top.clk", name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s7.a <{direction = 0 : i32, hierarchical_name = "top.a", name = "a", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s8.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s9.b <{direction = 0 : i32, hierarchical_name = "top.b", name = "b", node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s10.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.statement_block @s11.aa <{block_kind = 0 : i32, hierarchical_name = "top.aa", name = "aa", node_id = 11 : i64}> {
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.aa", block_symbol = @s1.$root::@s3.top::@s4.top::@s11.aa, node_id = 13 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 14 : i64}> {
              talos.sv.assertion.clocking <{node_id = 15 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 16 : i64}> {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.unary <{has_range = false, node_id = 18 : i64, operator_kind = 3 : i32, range_is_unbounded = false}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 19 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 22 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.aa", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s11.aa}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "always-pass", node_id = 23 : i64, semantic_type = !talos.ranged_packed_array<87 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 25 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.aa", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s11.aa}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "always-fail", node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<87 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s13.ar <{block_kind = 0 : i32, hierarchical_name = "top.ar", name = "ar", node_id = 27 : i64}> {
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 28 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.ar", block_symbol = @s1.$root::@s3.top::@s4.top::@s13.ar, node_id = 29 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 30 : i64}> {
              talos.sv.assertion.clocking <{node_id = 31 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 32 : i64}> {
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.unary <{has_range = true, node_id = 34 : i64, operator_kind = 3 : i32, range_is_unbounded = true, range_min = 2 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 35 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 37 : i64}> {
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s15.ee <{block_kind = 0 : i32, hierarchical_name = "top.ee", name = "ee", node_id = 38 : i64}> {
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 39 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.ee", block_symbol = @s1.$root::@s3.top::@s4.top::@s15.ee, node_id = 40 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 41 : i64}> {
              talos.sv.assertion.clocking <{node_id = 42 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 43 : i64}> {
                  talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.unary <{has_range = false, node_id = 45 : i64, operator_kind = 6 : i32, range_is_unbounded = false}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 46 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 48 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 49 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.ee", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s15.ee}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "eventually-pass", node_id = 50 : i64, semantic_type = !talos.ranged_packed_array<119 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 52 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.ee", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s15.ee}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "eventually-fail", node_id = 53 : i64, semantic_type = !talos.ranged_packed_array<119 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s17.er <{block_kind = 0 : i32, hierarchical_name = "top.er", name = "er", node_id = 54 : i64}> {
        }
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top", node_id = 55 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.er", block_symbol = @s1.$root::@s3.top::@s4.top::@s17.er, node_id = 56 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 57 : i64}> {
              talos.sv.assertion.clocking <{node_id = 58 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 59 : i64}> {
                  talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.unary <{has_range = true, node_id = 61 : i64, operator_kind = 6 : i32, range_is_unbounded = true, range_min = 2 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 62 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 64 : i64}> {
              }
            }
          }
        }
      }
    }
  }
}

// Weak always keeps one eligible count. False samples fail all eligible
// attempts; finite end-of-simulation succeeds the survivors through an Active
// final coordinator which dispatches the pass action in Reactive.
// CHECK: function = @unit_0.$concurrent_eos_count.14.always, block = 0, region = active
// CHECK: function = @unit_0.fork.14.0.0, block = 0, region = reactive
// CHECK: function = @unit_2.$concurrent_eos_count.41.s_eventually, block = 0, region = active
// CHECK-LABEL: simulation.func private @unit_0.fork.14.0.0(
// CHECK: simulation.bytes.constant "always-pass"
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_eos_count.14.always(
// CHECK-SAME: entry_kind = 2 : i32
// CHECK-SAME: home_region = 2 : i32
// CHECK-SAME: schedule.concurrent_eos_counted
// CHECK: simulation.ref.load
// CHECK: cf.cond_br
// CHECK: simulation.spawn @unit_0.fork.14.0.0
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.persistent_unary_aggregate_tokens
// CHECK-SAME: simulation.persistent_unary_kind = "always"
// CHECK-SAME: simulation.persistent_unary_minimum = 0 : i64
// CHECK: simulation.ref.alloc
// CHECK: simulation.spawn @unit_0.$concurrent_eos_count.14.always
// CHECK: simulation.assert.sampled_read
// CHECK: arith.select

// The [2:$] warm-up is one age bitset, not one process per attempt. This also
// permits holes between starts when assertion checking is disabled.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.persistent_unary_kind = "always"
// CHECK-SAME: simulation.persistent_unary_minimum = 2 : i64
// CHECK: arith.constant 2 : i64
// CHECK: cf.br ^bb1({{.*}} : i64, i64)
// CHECK: [[MATURE:%.*]] = arith.andi {{.*}}
// CHECK: arith.cmpi ne, [[MATURE]],
// CHECK: [[SHIFTED:%.*]] = arith.shli
// CHECK: [[RETAINED:%.*]] = arith.andi [[SHIFTED]],
// CHECK: arith.ori [[RETAINED]],

// Strong eventually succeeds every eligible attempt together on a true
// sample and fails every still-live attempt through the final coordinator.
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_eos_count.41.s_eventually(
// CHECK-SAME: entry_kind = 2 : i32
// CHECK-SAME: home_region = 2 : i32
// CHECK: simulation.spawn @unit_2.fork.41.1.1
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: simulation.persistent_unary_kind = "s_eventually"
// CHECK-SAME: simulation.persistent_unary_minimum = 0 : i64
// CHECK: simulation.spawn @unit_2.$concurrent_eos_count.41.s_eventually
// CHECK: simulation.assert.sampled_read
// CHECK: arith.select

// A ranged strong eventuality adds the same age bitset; final failure counts
// eligible attempts plus the set immature bits exactly.
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_eos_count.57.s_eventually(
// CHECK: [[ELIGIBLE:%.*]] = simulation.ref.load %arg1
// CHECK: [[IMMATURE:%.*]] = simulation.ref.load %arg2
// CHECK: cf.br [[POP_LOOP:\^bb[0-9]+]]([[IMMATURE]], [[ELIGIBLE]] : i64, i64)
// CHECK: [[POP_LOOP]]([[BITS:%.*]]: i64, [[COUNT:%.*]]: i64)
// CHECK: [[LESS_ONE:%.*]] = arith.subi [[BITS]],
// CHECK: [[NEXT_BITS:%.*]] = arith.andi [[BITS]], [[LESS_ONE]] : i64
// CHECK: [[NEXT_COUNT:%.*]] = arith.addi [[COUNT]],
// CHECK: cf.br [[POP_LOOP]]([[NEXT_BITS]], [[NEXT_COUNT]] : i64, i64)
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: simulation.persistent_unary_kind = "s_eventually"
// CHECK-SAME: simulation.persistent_unary_minimum = 2 : i64
// CHECK-COUNT-2: simulation.ref.alloc
// CHECK: arith.constant {{.*}}2 : i64
// CHECK: arith.cmpi ne
