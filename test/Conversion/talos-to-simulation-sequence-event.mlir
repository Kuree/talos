// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.t <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.t <{hierarchical_name = "t", is_uninstantiated = false, name = "t", node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t}> {
      talos.sv.symbol.instance_body @s4.t <{hierarchical_name = "t", name = "t", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "t.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "t.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "t.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.clocking_block @s31.cb <{hierarchical_name = "t.cb", is_default = true, is_global = false, name = "cb", node_id = 31 : i64}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 32 : i64}> {
            talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "t.clk", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
        }
        talos.sv.symbol.sequence @s8.seq <{default_clocking_path = "t.cb", default_clocking_symbol = @s1.$root::@s3.t::@s4.t::@s31.cb, has_default_instance = true, hierarchical_name = "t.seq", name = "seq", node_id = 8 : i64, port_count = 0 : i64, port_paths = [], port_symbols = []}> {
          talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 9 : i64, referenced_path = "t.seq", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s8.seq, semantic_type = !talos.sequence}> {
            talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 3 : i64, min = 1 : i64}], node_id = 13 : i64}> {
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 14 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "t.a", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 16 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "t.b", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "t", node_id = 18 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 19 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 20 : i64}> {
              talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 21 : i64, referenced_path = "t.seq", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s8.seq, semantic_type = !talos.sequence}> {
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 3 : i64, min = 1 : i64}], node_id = 25 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 26 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "t.a", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 28 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "t.b", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 30 : i64}> {
            }
          }
        }
      }
    }
  }
}

// The declaration becomes one time-zero monitor in Observed. It tracks every
// overlapping attempt and triggers a shared static endpoint event on success.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: [[ENDPOINT:%arg[0-9]+]]: !simulation.event
// CHECK-SAME: home_region = 8 : i32
// CHECK-DAG: arith.constant 2 : i64
// CHECK-DAG: arith.constant 4 : i64
// CHECK-DAG: arith.constant 8 : i64
// CHECK: simulation.suspend.edge posedge
// CHECK-SAME: resume_region = 8 : i32
// CHECK: simulation.event.trigger [[ENDPOINT]] nonblocking = false

// The procedural control waits on that endpoint, independently of sequence
// start time, and resumes after the Observed region that detects the endpoint.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: [[WAIT_ENDPOINT:%arg[0-9]+]]: !simulation.event
// CHECK: simulation.suspend.event [[WAIT_ENDPOINT]]
// CHECK-SAME: resume_region = 9 : i32
// CHECK-NOT: talos.sv.
