// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 16.12: a disable condition counts from the start of an
// attempt to its end, both inclusive. The first four properties end every
// attempt in the Observed evaluation that starts it. The test of the current
// value there is the whole rule, and no process watches the condition. The
// attempts of the others can reach a later clock tick, or their monitor does
// not prove that they cannot, and a process watches the condition for each.
//
//   module top;
//     bit clk, r, a, b;
//     assert property (@(posedge clk) disable iff (r) a);
//     assume property (@(posedge clk) disable iff (r) a |-> b);
//     cover property (@(posedge clk) disable iff (r) strong(a)) b = 1;
//     assert property (@(posedge clk) disable iff (r) not (a #-# b));
//     assert property (@(posedge clk) disable iff (r) a |=> b);
//     assert property (@(posedge clk) disable iff (r) a ##1 b);
//     assert property (@(posedge clk) disable iff (r) sync_reject_on (b) a);
//     assert property (@(posedge clk) disable iff (r) a |-> s_eventually b);
//     assert property (@(posedge clk) disable iff (r) a |-> b or (a ##1 b));
//   endmodule

// CHECK-LABEL: simulation.func @__talos_root(
// CHECK-NOT: concurrent_cancel
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: simulation.ref.alloc
// CHECK: simulation.suspend.edge posedge %arg1 to ^[[TICK:.+]] <{resume_region = 8
// CHECK: ^[[TICK]]:
// CHECK-NEXT: %[[OFF:.+]] = simulation.ref.load %arg2
// CHECK-NEXT: cf.cond_br %[[OFF]], ^{{.+}}, ^[[EVALUATE:.+]]
// CHECK: ^[[EVALUATE]]:
// CHECK-NEXT: simulation.assert.sampled_read %arg0 from %arg3
// CHECK-NOT: concurrent_cancel
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: concurrent_cancel
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-NOT: concurrent_cancel
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.func private @unit_4.$concurrent_cancel.
// CHECK: simulation.spawn @unit_4.$concurrent_cancel.
// CHECK: simulation.func private @unit_5.$concurrent_cancel.
// CHECK: simulation.spawn @unit_5.$concurrent_cancel.
// CHECK: simulation.func private @unit_6.$concurrent_cancel.
// CHECK: simulation.spawn @unit_6.$concurrent_cancel.
// CHECK: simulation.func private @unit_7.$concurrent_cancel.
// CHECK: simulation.spawn @unit_7.$concurrent_cancel.
// CHECK: simulation.func private @unit_8.$concurrent_cancel.
// CHECK: simulation.spawn @unit_8.$concurrent_cancel.

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"watcher.sv", 1, 1, "watcher.sv", 12, 10, "">, source_end_column = 10 : i64, source_end_line = 12 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 1, 1, "watcher.sv", 12, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"watcher.sv", 1, 1, "watcher.sv", 13, 1, "">, source_end_column = 1 : i64, source_end_line = 13 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 1, 1, "watcher.sv", 13, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"watcher.sv", 1, 8, "watcher.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 1, 8, "watcher.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"watcher.sv", 1, 1, "watcher.sv", 12, 10, "">, source_end_column = 10 : i64, source_end_line = 12 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 1, 1, "watcher.sv", 12, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, original_source_range = !talos.source_range<"watcher.sv", 2, 7, "watcher.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 2, 7, "watcher.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.variable @s6.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 6 : i64, original_source_range = !talos.source_range<"watcher.sv", 2, 12, "watcher.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 2, 12, "watcher.sv", 2, 13, "">}> {
        }
        talos.sv.symbol.variable @s7.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 7 : i64, original_source_range = !talos.source_range<"watcher.sv", 2, 15, "watcher.sv", 2, 16, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 16 : i64, source_end_line = 2 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 2, 15, "watcher.sv", 2, 16, "">}> {
        }
        talos.sv.symbol.variable @s8.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 8 : i64, original_source_range = !talos.source_range<"watcher.sv", 2, 18, "watcher.sv", 2, 19, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 19 : i64, source_end_line = 2 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 2, 18, "watcher.sv", 2, 19, "">}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, original_source_range = !talos.source_range<"watcher.sv", 3, 3, "watcher.sv", 3, 54, "">, procedure_kind = 2 : i32, source_end_column = 54 : i64, source_end_line = 3 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 3, 3, "watcher.sv", 3, 54, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 10 : i64, original_source_range = !talos.source_range<"watcher.sv", 3, 3, "watcher.sv", 3, 54, "">, source_end_column = 54 : i64, source_end_line = 3 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 3, 3, "watcher.sv", 3, 54, "">}> attributes {simulation.vpi_assertion_clock = 12 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 11 : i64, original_source_range = !talos.source_range<"watcher.sv", 3, 20, "watcher.sv", 3, 52, "">, source_end_column = 52 : i64, source_end_line = 3 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 3, 20, "watcher.sv", 3, 52, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 12 : i64, original_source_range = !talos.source_range<"watcher.sv", 3, 22, "watcher.sv", 3, 33, "">, source_end_column = 33 : i64, source_end_line = 3 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 3, 22, "watcher.sv", 3, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, original_source_range = !talos.source_range<"watcher.sv", 3, 30, "watcher.sv", 3, 33, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 3 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 3, 30, "watcher.sv", 3, 33, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 14 : i64, original_source_range = !talos.source_range<"watcher.sv", 3, 35, "watcher.sv", 3, 50, "">, source_end_column = 50 : i64, source_end_line = 3 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 3, 35, "watcher.sv", 3, 50, "">}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, original_source_range = !talos.source_range<"watcher.sv", 3, 48, "watcher.sv", 3, 49, "">, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 49 : i64, source_end_line = 3 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 3, 48, "watcher.sv", 3, 49, "">}> attributes {is_signed = false} {
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 16 : i64, original_source_range = !talos.source_range<"watcher.sv", 3, 51, "watcher.sv", 3, 52, "">, repetition_is_unbounded = false, source_end_column = 52 : i64, source_end_line = 3 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 3, 51, "watcher.sv", 3, 52, "">}> {
                  talos.sv.expression.named_value <{node_id = 17 : i64, original_source_range = !talos.source_range<"watcher.sv", 3, 51, "watcher.sv", 3, 52, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 52 : i64, source_end_line = 3 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 3, 51, "watcher.sv", 3, 52, "">}> attributes {is_signed = false} {
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 18 : i64, original_source_range = !talos.source_range<"watcher.sv", 3, 53, "watcher.sv", 3, 54, "">, source_end_column = 54 : i64, source_end_line = 3 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 3, 53, "watcher.sv", 3, 54, "">}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 19 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 3, "watcher.sv", 4, 60, "">, procedure_kind = 2 : i32, source_end_column = 60 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 3, "watcher.sv", 4, 60, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 1 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 20 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 3, "watcher.sv", 4, 60, "">, source_end_column = 60 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 3, "watcher.sv", 4, 60, "">}> attributes {simulation.vpi_assertion_clock = 22 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 21 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 20, "watcher.sv", 4, 58, "">, source_end_column = 58 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 20, "watcher.sv", 4, 58, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 22 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 22, "watcher.sv", 4, 33, "">, source_end_column = 33 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 22, "watcher.sv", 4, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 23 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 30, "watcher.sv", 4, 33, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 30, "watcher.sv", 4, 33, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 24 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 35, "watcher.sv", 4, 50, "">, source_end_column = 50 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 35, "watcher.sv", 4, 50, "">}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 48, "watcher.sv", 4, 49, "">, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 49 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 48, "watcher.sv", 4, 49, "">}> attributes {is_signed = false} {
                }
                talos.sv.assertion.binary <{node_id = 26 : i64, operator_kind = 11 : i32, operator_range = !talos.source_range<"watcher.sv", 4, 53, "watcher.sv", 4, 56, "">, original_source_range = !talos.source_range<"watcher.sv", 4, 51, "watcher.sv", 4, 58, "">, source_end_column = 58 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 51, "watcher.sv", 4, 58, "">}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 27 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 51, "watcher.sv", 4, 52, "">, repetition_is_unbounded = false, source_end_column = 52 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 51, "watcher.sv", 4, 52, "">}> {
                    talos.sv.expression.named_value <{node_id = 28 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 51, "watcher.sv", 4, 52, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 52 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 51, "watcher.sv", 4, 52, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 29 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 57, "watcher.sv", 4, 58, "">, repetition_is_unbounded = false, source_end_column = 58 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 57, "watcher.sv", 4, 58, "">}> {
                    talos.sv.expression.named_value <{node_id = 30 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 57, "watcher.sv", 4, 58, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 58 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 57, "watcher.sv", 4, 58, "">}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 31 : i64, original_source_range = !talos.source_range<"watcher.sv", 4, 59, "watcher.sv", 4, 60, "">, source_end_column = 60 : i64, source_end_line = 4 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 4, 59, "watcher.sv", 4, 60, "">}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 32 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 3, "watcher.sv", 5, 67, "">, procedure_kind = 2 : i32, source_end_column = 67 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 3, "watcher.sv", 5, 67, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 2 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 33 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 3, "watcher.sv", 5, 67, "">, source_end_column = 67 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 3, "watcher.sv", 5, 67, "">}> attributes {simulation.vpi_assertion_clock = 35 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 34 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 19, "watcher.sv", 5, 59, "">, source_end_column = 59 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 19, "watcher.sv", 5, 59, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 35 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 21, "watcher.sv", 5, 32, "">, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 21, "watcher.sv", 5, 32, "">}> {
                talos.sv.expression.named_value <{node_id = 36 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 29, "watcher.sv", 5, 32, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 29, "watcher.sv", 5, 32, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 37 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 34, "watcher.sv", 5, 49, "">, source_end_column = 49 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 34, "watcher.sv", 5, 49, "">}> {
                talos.sv.expression.named_value <{node_id = 38 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 47, "watcher.sv", 5, 48, "">, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 48 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 47, "watcher.sv", 5, 48, "">}> attributes {is_signed = false} {
                }
                talos.sv.assertion.strong_weak <{node_id = 39 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 50, "watcher.sv", 5, 59, "">, source_end_column = 59 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 50, "watcher.sv", 5, 59, "">, strength = 0 : i32}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 40 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 57, "watcher.sv", 5, 58, "">, repetition_is_unbounded = false, source_end_column = 58 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 57, "watcher.sv", 5, 58, "">}> {
                    talos.sv.expression.named_value <{node_id = 41 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 57, "watcher.sv", 5, 58, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 58 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 57, "watcher.sv", 5, 58, "">}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 42 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 61, "watcher.sv", 5, 67, "">, source_end_column = 67 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 61, "watcher.sv", 5, 67, "">}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 61, "watcher.sv", 5, 66, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 66 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 61, "watcher.sv", 5, 66, "">}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 44 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 61, "watcher.sv", 5, 62, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 62 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 61, "watcher.sv", 5, 62, "">}> attributes {is_signed = false} {
                }
                talos.sv.expression.conversion <{node_id = 45 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 65, "watcher.sv", 5, 66, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 66 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 65, "watcher.sv", 5, 66, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 46 : i64, original_source_range = !talos.source_range<"watcher.sv", 5, 65, "watcher.sv", 5, 66, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 66 : i64, source_end_line = 5 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 5, 65, "watcher.sv", 5, 66, "">}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 47 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 3, "watcher.sv", 6, 66, "">, procedure_kind = 2 : i32, source_end_column = 66 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 3, "watcher.sv", 6, 66, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 48 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 3, "watcher.sv", 6, 66, "">, source_end_column = 66 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 3, "watcher.sv", 6, 66, "">}> attributes {simulation.vpi_assertion_clock = 50 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 49 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 20, "watcher.sv", 6, 64, "">, source_end_column = 64 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 20, "watcher.sv", 6, 64, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 50 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 22, "watcher.sv", 6, 33, "">, source_end_column = 33 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 22, "watcher.sv", 6, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 51 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 30, "watcher.sv", 6, 33, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 30, "watcher.sv", 6, 33, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 52 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 35, "watcher.sv", 6, 50, "">, source_end_column = 50 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 35, "watcher.sv", 6, 50, "">}> {
                talos.sv.expression.named_value <{node_id = 53 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 48, "watcher.sv", 6, 49, "">, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 49 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 48, "watcher.sv", 6, 49, "">}> attributes {is_signed = false} {
                }
                talos.sv.assertion.unary <{has_range = false, node_id = 54 : i64, operator_kind = 0 : i32, original_source_range = !talos.source_range<"watcher.sv", 6, 51, "watcher.sv", 6, 64, "">, range_is_unbounded = false, source_end_column = 64 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 51, "watcher.sv", 6, 64, "">}> {
                  talos.sv.assertion.binary <{node_id = 55 : i64, operator_kind = 13 : i32, operator_range = !talos.source_range<"watcher.sv", 6, 58, "watcher.sv", 6, 61, "">, original_source_range = !talos.source_range<"watcher.sv", 6, 55, "watcher.sv", 6, 64, "">, source_end_column = 64 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 55, "watcher.sv", 6, 64, "">}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 56 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 56, "watcher.sv", 6, 57, "">, repetition_is_unbounded = false, source_end_column = 57 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 56, "watcher.sv", 6, 57, "">}> {
                      talos.sv.expression.named_value <{node_id = 57 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 56, "watcher.sv", 6, 57, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 57 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 56, "watcher.sv", 6, 57, "">}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 58 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 62, "watcher.sv", 6, 63, "">, repetition_is_unbounded = false, source_end_column = 63 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 62, "watcher.sv", 6, 63, "">}> {
                      talos.sv.expression.named_value <{node_id = 59 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 62, "watcher.sv", 6, 63, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 63 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 62, "watcher.sv", 6, 63, "">}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 60 : i64, original_source_range = !talos.source_range<"watcher.sv", 6, 65, "watcher.sv", 6, 66, "">, source_end_column = 66 : i64, source_end_line = 6 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 6, 65, "watcher.sv", 6, 66, "">}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 61 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 3, "watcher.sv", 7, 60, "">, procedure_kind = 2 : i32, source_end_column = 60 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 3, "watcher.sv", 7, 60, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 62 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 3, "watcher.sv", 7, 60, "">, source_end_column = 60 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 3, "watcher.sv", 7, 60, "">}> attributes {simulation.vpi_assertion_clock = 64 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 63 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 20, "watcher.sv", 7, 58, "">, source_end_column = 58 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 20, "watcher.sv", 7, 58, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 64 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 22, "watcher.sv", 7, 33, "">, source_end_column = 33 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 22, "watcher.sv", 7, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 65 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 30, "watcher.sv", 7, 33, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 30, "watcher.sv", 7, 33, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 66 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 35, "watcher.sv", 7, 50, "">, source_end_column = 50 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 35, "watcher.sv", 7, 50, "">}> {
                talos.sv.expression.named_value <{node_id = 67 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 48, "watcher.sv", 7, 49, "">, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 49 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 48, "watcher.sv", 7, 49, "">}> attributes {is_signed = false} {
                }
                talos.sv.assertion.binary <{node_id = 68 : i64, operator_kind = 12 : i32, operator_range = !talos.source_range<"watcher.sv", 7, 53, "watcher.sv", 7, 56, "">, original_source_range = !talos.source_range<"watcher.sv", 7, 51, "watcher.sv", 7, 58, "">, source_end_column = 58 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 51, "watcher.sv", 7, 58, "">}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 69 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 51, "watcher.sv", 7, 52, "">, repetition_is_unbounded = false, source_end_column = 52 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 51, "watcher.sv", 7, 52, "">}> {
                    talos.sv.expression.named_value <{node_id = 70 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 51, "watcher.sv", 7, 52, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 52 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 51, "watcher.sv", 7, 52, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 71 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 57, "watcher.sv", 7, 58, "">, repetition_is_unbounded = false, source_end_column = 58 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 57, "watcher.sv", 7, 58, "">}> {
                    talos.sv.expression.named_value <{node_id = 72 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 57, "watcher.sv", 7, 58, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 58 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 57, "watcher.sv", 7, 58, "">}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 73 : i64, original_source_range = !talos.source_range<"watcher.sv", 7, 59, "watcher.sv", 7, 60, "">, source_end_column = 60 : i64, source_end_line = 7 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 7, 59, "watcher.sv", 7, 60, "">}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 74 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 3, "watcher.sv", 8, 60, "">, procedure_kind = 2 : i32, source_end_column = 60 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 3, "watcher.sv", 8, 60, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 75 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 3, "watcher.sv", 8, 60, "">, source_end_column = 60 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 3, "watcher.sv", 8, 60, "">}> attributes {simulation.vpi_assertion_clock = 77 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 76 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 20, "watcher.sv", 8, 58, "">, source_end_column = 58 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 20, "watcher.sv", 8, 58, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 77 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 22, "watcher.sv", 8, 33, "">, source_end_column = 33 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 22, "watcher.sv", 8, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 78 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 30, "watcher.sv", 8, 33, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 30, "watcher.sv", 8, 33, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 79 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 35, "watcher.sv", 8, 50, "">, source_end_column = 50 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 35, "watcher.sv", 8, 50, "">}> {
                talos.sv.expression.named_value <{node_id = 80 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 48, "watcher.sv", 8, 49, "">, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 49 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 48, "watcher.sv", 8, 49, "">}> attributes {is_signed = false} {
                }
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64, source_range = !talos.source_range<"watcher.sv", 8, 55, "watcher.sv", 8, 56, "">}], node_id = 81 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 51, "watcher.sv", 8, 58, "">, source_end_column = 58 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 51, "watcher.sv", 8, 58, "">}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 82 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 51, "watcher.sv", 8, 52, "">, repetition_is_unbounded = false, source_end_column = 52 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 51, "watcher.sv", 8, 52, "">}> {
                    talos.sv.expression.named_value <{node_id = 83 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 51, "watcher.sv", 8, 52, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 52 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 51, "watcher.sv", 8, 52, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 84 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 57, "watcher.sv", 8, 58, "">, repetition_is_unbounded = false, source_end_column = 58 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 57, "watcher.sv", 8, 58, "">}> {
                    talos.sv.expression.named_value <{node_id = 85 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 57, "watcher.sv", 8, 58, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 58 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 57, "watcher.sv", 8, 58, "">}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 86 : i64, original_source_range = !talos.source_range<"watcher.sv", 8, 59, "watcher.sv", 8, 60, "">, source_end_column = 60 : i64, source_end_line = 8 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 8, 59, "watcher.sv", 8, 60, "">}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 87 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 3, "watcher.sv", 9, 73, "">, procedure_kind = 2 : i32, source_end_column = 73 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 3, "watcher.sv", 9, 73, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 88 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 3, "watcher.sv", 9, 73, "">, source_end_column = 73 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 3, "watcher.sv", 9, 73, "">}> attributes {simulation.vpi_assertion_clock = 90 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 89 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 20, "watcher.sv", 9, 71, "">, source_end_column = 71 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 20, "watcher.sv", 9, 71, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 90 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 22, "watcher.sv", 9, 33, "">, source_end_column = 33 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 22, "watcher.sv", 9, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 91 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 30, "watcher.sv", 9, 33, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 30, "watcher.sv", 9, 33, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 92 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 35, "watcher.sv", 9, 50, "">, source_end_column = 50 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 35, "watcher.sv", 9, 50, "">}> {
                talos.sv.expression.named_value <{node_id = 93 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 48, "watcher.sv", 9, 49, "">, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 49 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 48, "watcher.sv", 9, 49, "">}> attributes {is_signed = false} {
                }
                talos.sv.assertion.abort <{action = 1 : i32, is_synchronous = true, node_id = 94 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 51, "watcher.sv", 9, 71, "">, source_end_column = 71 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 51, "watcher.sv", 9, 71, "">}> {
                  talos.sv.expression.named_value <{node_id = 95 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 67, "watcher.sv", 9, 68, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 68 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 67, "watcher.sv", 9, 68, "">}> attributes {is_signed = false} {
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 96 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 70, "watcher.sv", 9, 71, "">, repetition_is_unbounded = false, source_end_column = 71 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 70, "watcher.sv", 9, 71, "">}> {
                    talos.sv.expression.named_value <{node_id = 97 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 70, "watcher.sv", 9, 71, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 71 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 70, "watcher.sv", 9, 71, "">}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 98 : i64, original_source_range = !talos.source_range<"watcher.sv", 9, 72, "watcher.sv", 9, 73, "">, source_end_column = 73 : i64, source_end_line = 9 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 9, 72, "watcher.sv", 9, 73, "">}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 99 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 3, "watcher.sv", 10, 73, "">, procedure_kind = 2 : i32, source_end_column = 73 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 3, "watcher.sv", 10, 73, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 100 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 3, "watcher.sv", 10, 73, "">, source_end_column = 73 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 3, "watcher.sv", 10, 73, "">}> attributes {simulation.vpi_assertion_clock = 102 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 101 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 20, "watcher.sv", 10, 71, "">, source_end_column = 71 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 20, "watcher.sv", 10, 71, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 102 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 22, "watcher.sv", 10, 33, "">, source_end_column = 33 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 22, "watcher.sv", 10, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 103 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 30, "watcher.sv", 10, 33, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 30, "watcher.sv", 10, 33, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 104 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 35, "watcher.sv", 10, 50, "">, source_end_column = 50 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 35, "watcher.sv", 10, 50, "">}> {
                talos.sv.expression.named_value <{node_id = 105 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 48, "watcher.sv", 10, 49, "">, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 49 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 48, "watcher.sv", 10, 49, "">}> attributes {is_signed = false} {
                }
                talos.sv.assertion.binary <{node_id = 106 : i64, operator_kind = 11 : i32, operator_range = !talos.source_range<"watcher.sv", 10, 53, "watcher.sv", 10, 56, "">, original_source_range = !talos.source_range<"watcher.sv", 10, 51, "watcher.sv", 10, 71, "">, source_end_column = 71 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 51, "watcher.sv", 10, 71, "">}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 107 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 51, "watcher.sv", 10, 52, "">, repetition_is_unbounded = false, source_end_column = 52 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 51, "watcher.sv", 10, 52, "">}> {
                    talos.sv.expression.named_value <{node_id = 108 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 51, "watcher.sv", 10, 52, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 52 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 51, "watcher.sv", 10, 52, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.unary <{has_range = false, node_id = 109 : i64, operator_kind = 6 : i32, original_source_range = !talos.source_range<"watcher.sv", 10, 57, "watcher.sv", 10, 71, "">, range_is_unbounded = false, source_end_column = 71 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 57, "watcher.sv", 10, 71, "">}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 110 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 70, "watcher.sv", 10, 71, "">, repetition_is_unbounded = false, source_end_column = 71 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 70, "watcher.sv", 10, 71, "">}> {
                      talos.sv.expression.named_value <{node_id = 111 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 70, "watcher.sv", 10, 71, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 71 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 70, "watcher.sv", 10, 71, "">}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 112 : i64, original_source_range = !talos.source_range<"watcher.sv", 10, 72, "watcher.sv", 10, 73, "">, source_end_column = 73 : i64, source_end_line = 10 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 10, 72, "watcher.sv", 10, 73, "">}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s17 <{hierarchical_name = "top", node_id = 113 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 3, "watcher.sv", 11, 73, "">, procedure_kind = 2 : i32, source_end_column = 73 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 3, "watcher.sv", 11, 73, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 114 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 3, "watcher.sv", 11, 73, "">, source_end_column = 73 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 3, "watcher.sv", 11, 73, "">}> attributes {simulation.vpi_assertion_clock = 116 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 115 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 20, "watcher.sv", 11, 71, "">, source_end_column = 71 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 20, "watcher.sv", 11, 71, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 116 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 22, "watcher.sv", 11, 33, "">, source_end_column = 33 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 22, "watcher.sv", 11, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 117 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 30, "watcher.sv", 11, 33, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 30, "watcher.sv", 11, 33, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 118 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 35, "watcher.sv", 11, 50, "">, source_end_column = 50 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 35, "watcher.sv", 11, 50, "">}> {
                talos.sv.expression.named_value <{node_id = 119 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 48, "watcher.sv", 11, 49, "">, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 49 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 48, "watcher.sv", 11, 49, "">}> attributes {is_signed = false} {
                }
                talos.sv.assertion.binary <{node_id = 120 : i64, operator_kind = 11 : i32, operator_range = !talos.source_range<"watcher.sv", 11, 53, "watcher.sv", 11, 56, "">, original_source_range = !talos.source_range<"watcher.sv", 11, 51, "watcher.sv", 11, 71, "">, source_end_column = 71 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 51, "watcher.sv", 11, 71, "">}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 121 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 51, "watcher.sv", 11, 52, "">, repetition_is_unbounded = false, source_end_column = 52 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 51, "watcher.sv", 11, 52, "">}> {
                    talos.sv.expression.named_value <{node_id = 122 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 51, "watcher.sv", 11, 52, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 52 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 51, "watcher.sv", 11, 52, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.binary <{node_id = 123 : i64, operator_kind = 1 : i32, operator_range = !talos.source_range<"watcher.sv", 11, 59, "watcher.sv", 11, 61, "">, original_source_range = !talos.source_range<"watcher.sv", 11, 57, "watcher.sv", 11, 71, "">, source_end_column = 71 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 57, "watcher.sv", 11, 71, "">}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 124 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 57, "watcher.sv", 11, 58, "">, repetition_is_unbounded = false, source_end_column = 58 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 57, "watcher.sv", 11, 58, "">}> {
                      talos.sv.expression.named_value <{node_id = 125 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 57, "watcher.sv", 11, 58, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 58 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 57, "watcher.sv", 11, 58, "">}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64, source_range = !talos.source_range<"watcher.sv", 11, 67, "watcher.sv", 11, 68, "">}], node_id = 126 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 62, "watcher.sv", 11, 71, "">, source_end_column = 71 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 62, "watcher.sv", 11, 71, "">}> {
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 127 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 63, "watcher.sv", 11, 64, "">, repetition_is_unbounded = false, source_end_column = 64 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 63, "watcher.sv", 11, 64, "">}> {
                        talos.sv.expression.named_value <{node_id = 128 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 63, "watcher.sv", 11, 64, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 64 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 63, "watcher.sv", 11, 64, "">}> attributes {is_signed = false} {
                        }
                      }
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 129 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 69, "watcher.sv", 11, 70, "">, repetition_is_unbounded = false, source_end_column = 70 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 69, "watcher.sv", 11, 70, "">}> {
                        talos.sv.expression.named_value <{node_id = 130 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 69, "watcher.sv", 11, 70, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 70 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 69, "watcher.sv", 11, 70, "">}> attributes {is_signed = false} {
                        }
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 131 : i64, original_source_range = !talos.source_range<"watcher.sv", 11, 72, "watcher.sv", 11, 73, "">, source_end_column = 73 : i64, source_end_line = 11 : i64, source_file = "watcher.sv", source_range = !talos.source_range<"watcher.sv", 11, 72, "watcher.sv", 11, 73, "">}> {
            }
          }
        }
      }
    }
  }
}
