// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @s0.expect_test <{definition_kind = 2 : i32, hierarchical_name = "expect_test", name = "expect_test", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.expect_test <{hierarchical_name = "expect_test", is_uninstantiated = false, name = "expect_test", node_id = 3 : i64, referenced_path = "expect_test", referenced_symbol = @s0.expect_test}> {
      talos.sv.symbol.instance_body @s4.expect_test <{hierarchical_name = "expect_test", name = "expect_test", node_id = 4 : i64}> {
        talos.sv.symbol.port @s5.enable <{direction = 0 : i32, hierarchical_name = "expect_test.enable", name = "enable", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.enable <{hierarchical_name = "expect_test.enable", lifetime = 1 : i32, name = "enable", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.property @s7.named_property <{has_default_instance = true, hierarchical_name = "expect_test.named_property", name = "named_property", node_id = 7 : i64, port_count = 0 : i64, port_paths = [], port_symbols = []}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "expect_test", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 5 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 9 : i64}> {
            talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 10 : i64, repetition_is_unbounded = false}> {
              talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 11 : i64, referenced_path = "expect_test.named_property", referenced_symbol = @s1.$root::@s3.expect_test::@s4.expect_test::@s7.named_property, semantic_type = !talos.property}> {
                talos.sv.assertion.clocking <{node_id = 12 : i64}> {
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 13 : i64}> {
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "expect_test.enable", referenced_symbol = @s1.$root::@s3.expect_test::@s4.expect_test::@s6.enable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 15 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 16 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "expect_test.enable", referenced_symbol = @s1.$root::@s3.expect_test::@s4.expect_test::@s6.enable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 18 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "expect_test.enable", referenced_symbol = @s1.$root::@s3.expect_test::@s4.expect_test::@s6.enable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 20 : i64}> {
            }
          }
        }
      }
    }
  }
}

// A one-shot Observed monitor reports through a private result/event pair.
// The blocked procedural caller resumes in Reactive before dispatching its
// pass/fail action and then continues normally.
// CHECK: simulation.func private @[[MONITOR:[^(]+]](
// CHECK-SAME: domain = 0 : i32
// The monitor starts in the region of the program thread that executes
// expect (Reactive, 10); its waits resume in Observed.
// CHECK-SAME: home_region = 10 : i32
// CHECK-SAME: simulation.expect_monitor_actor
// CHECK: simulation.suspend.edge posedge
// CHECK-SAME: resume_region = 8 : i32
// CHECK: %[[SUCCESS:.*]] = arith.constant {{.*}}true
// CHECK: simulation.ref.store %[[SUCCESS]]
// CHECK: simulation.event.trigger
// CHECK: %[[FAILURE:.*]] = arith.constant {{.*}}false
// CHECK: simulation.ref.store %[[FAILURE]]
// CHECK: simulation.event.trigger
// CHECK: simulation.suspend.edge posedge
// CHECK-SAME: resume_region = 8 : i32
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: domain = 1 : i32
// CHECK-SAME: home_region = 10 : i32
// CHECK: %[[DONE:.*]] = simulation.event.create
// CHECK: simulation.spawn @[[MONITOR]]
// The caller resumes after Observed: in Active, or in Reactive in a program.
// CHECK: simulation.suspend.event %[[DONE]]
// CHECK-SAME: resume_region = 9 : i32
// CHECK: simulation.ref.load
// CHECK: cf.cond_br
// CHECK: expect failed.
