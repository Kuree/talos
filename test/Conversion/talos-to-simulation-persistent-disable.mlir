// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --implicit-check-not='$concurrent_revoke'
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
        talos.sv.symbol.port @s7.rst <{direction = 0 : i32, hierarchical_name = "top.rst", name = "rst", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s8.rst <{hierarchical_name = "top.rst", lifetime = 1 : i32, name = "rst", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s9.a <{direction = 0 : i32, hierarchical_name = "top.a", name = "a", node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s10.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s11.b <{direction = 0 : i32, hierarchical_name = "top.b", name = "b", node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s12.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s13.hit <{direction = 1 : i32, hierarchical_name = "top.hit", name = "hit", node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s14.hit <{hierarchical_name = "top.hit", lifetime = 1 : i32, name = "hit", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.statement_block @s15.d0 <{block_kind = 0 : i32, hierarchical_name = "top.d0", name = "d0", node_id = 15 : i64}> {
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.d0", block_symbol = @s1.$root::@s3.top::@s4.top::@s15.d0, node_id = 17 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 18 : i64}> {
              talos.sv.assertion.clocking <{node_id = 19 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 20 : i64}> {
                  talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.disable_iff <{node_id = 22 : i64}> {
                  talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.rst", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.rst, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = true, min = 2 : i64}], node_id = 24 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 25 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 27 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
                talos.sv.expression.unary_op <{node_id = 30 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.hit, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
                talos.sv.expression.unary_op <{node_id = 33 : i64, operator_kind = 13 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.hit, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s17.d1 <{block_kind = 0 : i32, hierarchical_name = "top.d1", name = "d1", node_id = 35 : i64}> {
        }
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top", node_id = 36 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.d1", block_symbol = @s1.$root::@s3.top::@s4.top::@s17.d1, node_id = 37 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 38 : i64}> {
              talos.sv.assertion.clocking <{node_id = 39 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 40 : i64}> {
                  talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.disable_iff <{node_id = 42 : i64}> {
                  talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.rst", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.rst, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.assertion.unary <{has_range = true, node_id = 44 : i64, operator_kind = 6 : i32, range_is_unbounded = true, range_min = 1 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 45 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 47 : i64}> {
                talos.sv.expression.unary_op <{node_id = 48 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.hit, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
                talos.sv.expression.unary_op <{node_id = 51 : i64, operator_kind = 13 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.hit, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s19.d2 <{block_kind = 0 : i32, hierarchical_name = "top.d2", name = "d2", node_id = 53 : i64}> {
        }
        talos.sv.symbol.procedural_block @s20 <{hierarchical_name = "top", node_id = 54 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.d2", block_symbol = @s1.$root::@s3.top::@s4.top::@s19.d2, node_id = 55 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 56 : i64}> {
              talos.sv.assertion.clocking <{node_id = 57 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 58 : i64}> {
                  talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.disable_iff <{node_id = 60 : i64}> {
                  talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.rst", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.rst, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.assertion.binary <{node_id = 62 : i64, operator_kind = 7 : i32}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 63 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 65 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 67 : i64}> {
                talos.sv.expression.unary_op <{node_id = 68 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.hit, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 70 : i64}> {
                talos.sv.expression.unary_op <{node_id = 71 : i64, operator_kind = 13 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.hit, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s21.d3 <{block_kind = 0 : i32, hierarchical_name = "top.d3", name = "d3", node_id = 73 : i64}> {
        }
        talos.sv.symbol.procedural_block @s22 <{hierarchical_name = "top", node_id = 74 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.d3", block_symbol = @s1.$root::@s3.top::@s4.top::@s21.d3, node_id = 75 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 76 : i64}> {
              talos.sv.assertion.clocking <{node_id = 77 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 78 : i64}> {
                  talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.disable_iff <{node_id = 80 : i64}> {
                  talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "top.rst", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.rst, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 82 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 83 : i64, repetition_is_unbounded = true, repetition_kind = 2 : i32, repetition_min = 2 : i64}> {
                      talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 85 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 87 : i64}> {
                talos.sv.expression.unary_op <{node_id = 88 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.hit, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 90 : i64}> {
                talos.sv.expression.unary_op <{node_id = 91 : i64, operator_kind = 13 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "top.hit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.hit, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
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

// A queued report has no disable guard. A disable after the attempt ended does
// not cancel it (IEEE 1800-2023 16.12).
// CHECK-LABEL: simulation.func private @unit_0.fork.18.0.0(
// CHECK-NOT: arith.cmpi
// CHECK: simulation.return

// The final unbounded delay owns two aggregate cells. Asynchronous disable
// clears both cells, and EOS reads both.
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_cancel.18(
// CHECK-SAME: schedule.concurrent_cancel
// CHECK-SAME: schedule.detached_controls
// CHECK: simulation.suspend.observe
// CHECK-SAME: schedule.concurrent_cancel_level_true
// CHECK-COUNT-2: simulation.ref.store
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_eos_count.18.delay_weak(
// CHECK-SAME: schedule.concurrent_eos_counted
// A disable condition that is true when the simulation ends disables the
// attempts it would complete (IEEE 1800-2023 16.12).
// CHECK: [[DISABLED:%.*]] = simulation.call @observer_
// CHECK-NEXT: cf.cond_br [[DISABLED]], ^[[SKIP:bb[0-9]+]], ^[[COMPLETE:bb[0-9]+]]
// CHECK-NEXT: ^[[SKIP]]:
// CHECK-NEXT: simulation.return
// CHECK-NEXT: ^[[COMPLETE]]:
// CHECK-COUNT-2: simulation.ref.load
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.persistent_delay_monitor
// CHECK: simulation.spawn @unit_0.$concurrent_cancel.18
// CHECK: simulation.spawn @unit_0.$concurrent_eos_count.18.delay_weak
// CHECK: cf.cond_br
// CHECK: simulation.assert.sampled_read

// s_eventually[1:$] likewise owns its eligible count and warm-up age bitset.
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_cancel.38(
// CHECK-SAME: schedule.concurrent_cancel
// CHECK-COUNT-2: simulation.ref.store
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_eos_count.38.s_eventually(
// CHECK-COUNT-2: simulation.ref.load
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.persistent_unary_monitor
// CHECK: simulation.spawn @unit_1.$concurrent_cancel.38
// CHECK: simulation.spawn @unit_1.$concurrent_eos_count.38.s_eventually

// Strong until owns one live-attempt count; it now has strong EOS failure
// completion, and disable clears that count.
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_cancel.56(
// CHECK-SAME: schedule.concurrent_cancel
// CHECK-COUNT-1: simulation.ref.store
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_eos_count.56.until_strong(
// CHECK-SAME: schedule.concurrent_eos_counted
// CHECK-COUNT-1: simulation.ref.load
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: simulation.persistent_until_kind = "s_until"
// CHECK-SAME: simulation.persistent_until_strong
// CHECK: simulation.spawn @unit_2.$concurrent_cancel.56
// CHECK: simulation.spawn @unit_2.$concurrent_eos_count.56.until_strong

// The goto repetition DFA has four token cells. All four must be reset
// together, not just the first cell inherited from the bounded implementation.
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_cancel.76(
// CHECK-SAME: schedule.concurrent_cancel
// CHECK-COUNT-4: simulation.ref.store
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_eos_count.76.repetition_weak(
// CHECK-COUNT-4: simulation.ref.load
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: simulation.persistent_repetition_kind = "goto"
// CHECK-SAME: simulation.persistent_repetition_states = 4 : i64
// CHECK: simulation.spawn @unit_3.$concurrent_cancel.76
// CHECK: simulation.spawn @unit_3.$concurrent_eos_count.76.repetition_weak

// CHECK-COUNT-4: schedule.concurrent_cancel_observer
