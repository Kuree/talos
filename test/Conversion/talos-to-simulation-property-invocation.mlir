// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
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
        talos.sv.symbol.port @s11.c <{direction = 0 : i32, hierarchical_name = "top.c", name = "c", node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s12.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.sequence @s13.s <{has_default_instance = false, hierarchical_name = "top.s", name = "s", node_id = 13 : i64, port_count = 2 : i64, port_paths = ["top.s.x", "top.s.y"], port_symbols = [@s1.$root::@s3.top::@s4.top::@s13.s::@s14.x, @s1.$root::@s3.top::@s4.top::@s13.s::@s15.y]}> {
          talos.sv.symbol.assertion_port @s14.x <{has_default_value = false, hierarchical_name = "top.s.x", is_local_variable = false, name = "x", node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.symbol.assertion_port @s15.y <{has_default_value = true, hierarchical_name = "top.s.y", is_local_variable = false, name = "y", node_id = 15 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
        }
        talos.sv.symbol.property @s16.p <{has_default_instance = false, hierarchical_name = "top.p", name = "p", node_id = 16 : i64, port_count = 2 : i64, port_paths = ["top.p.x", "top.p.y"], port_symbols = [@s1.$root::@s3.top::@s4.top::@s16.p::@s17.x, @s1.$root::@s3.top::@s4.top::@s16.p::@s18.y]}> {
          talos.sv.symbol.assertion_port @s17.x <{has_default_value = false, hierarchical_name = "top.p.x", is_local_variable = false, name = "x", node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.symbol.assertion_port @s18.y <{has_default_value = true, hierarchical_name = "top.p.y", is_local_variable = false, name = "y", node_id = 18 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
        }
        talos.sv.symbol.statement_block @s19.ap <{block_kind = 0 : i32, hierarchical_name = "top.ap", name = "ap", node_id = 19 : i64}> {
        }
        talos.sv.symbol.procedural_block @s20 <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.ap", block_symbol = @s1.$root::@s3.top::@s4.top::@s19.ap, node_id = 21 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 22 : i64}> {
              talos.sv.assertion.clocking <{node_id = 23 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 24 : i64}> {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 26 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.assertion_instance <{argument_count = 2 : i64, argument_formal_paths = ["top.p.x", "top.p.y"], argument_formal_symbols = [@s1.$root::@s3.top::@s4.top::@s16.p::@s17.x, @s1.$root::@s3.top::@s4.top::@s16.p::@s18.y], argument_kinds = array<i64: 0, 0>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 27 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16.p, semantic_type = !talos.property}> attributes {is_signed = false} {
                    talos.sv.assertion.binary <{node_id = 28 : i64, operator_kind = 12 : i32}> {
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 29 : i64, repetition_is_unbounded = false}> {
                        talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                        }
                      }
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 31 : i64, repetition_is_unbounded = false}> {
                        talos.sv.expression.assertion_instance <{argument_count = 2 : i64, argument_formal_paths = ["top.s.x", "top.s.y"], argument_formal_symbols = [@s1.$root::@s3.top::@s4.top::@s13.s::@s14.x, @s1.$root::@s3.top::@s4.top::@s13.s::@s15.y], argument_kinds = array<i64: 0, 0>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 32 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.s, semantic_type = !talos.sequence}> attributes {is_signed = false} {
                          talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 33 : i64}> {
                            talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 34 : i64, repetition_is_unbounded = false}> {
                              talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                              }
                            }
                            talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 36 : i64, repetition_is_unbounded = false}> {
                              talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                              }
                            }
                          }
                          talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                          }
                          talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                          }
                        }
                      }
                    }
                    talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 42 : i64}> {
              }
            }
          }
        }
      }
    }
  }
}

// The expanded property body substitutes p(a)'s explicit a/default c, then
// the nested s(c)'s explicit c/default b. Retained actual/default children are
// semantic inventory and must not be evaluated again.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[CLK:[^:]+]]: !simulation.ref<!simulation.logic<1>>
// CHECK-SAME: %[[A:[^:]+]]: !simulation.ref<!simulation.logic<1>>
// CHECK-SAME: %[[B:[^:]+]]: !simulation.ref<!simulation.logic<1>>
// CHECK-SAME: %[[C:[^:]+]]: !simulation.ref<!simulation.logic<1>>
// CHECK: simulation.assert.sampled_read {{.*}} from %[[C]]
// CHECK: simulation.assert.sampled_read {{.*}} from %[[B]]
// CHECK: simulation.assert.sampled_read {{.*}} from %[[A]]
// CHECK-NOT: simulation.assert.sampled_read
