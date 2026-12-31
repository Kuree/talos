// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Compiler-internal processes that retain parent/control lifetime (such as
// procedural assign evaluators and expect monitors) carry
// schedule.detached_random so spawning them does not advance the parent
// process's RNG (IEEE 1800-2023 18.14.1). Real user fork branches carry
// neither schedule.detached_controls nor schedule.detached_random.
//
//   module top;
//     bit clk, a, b;
//     initial begin
//       assign b = a;
//       expect (@(posedge clk) 1'b1);
//       fork
//         begin end
//       join
//     end
//   endmodule

// CHECK: simulation.func private @[[EXPECT:unit_0\.fork\.15\.0\.16]](
// CHECK-SAME: attributes {schedule.detached_random, simulation.expect_monitor_actor
// CHECK: simulation.func private @[[EXPECT_EOS:unit_0\.fork\.15\.0\.16\.\$expect_eos\.15]](
// CHECK-SAME: attributes {schedule.detached_controls, simulation.expect_eos_coordinator
// CHECK: simulation.func private @[[REAL_FORK:unit_0\.fork\.22\.1\.0]](
// CHECK-SAME: attributes {simulation.hierarchical_name = "top.$code_unit_8.$fork.22.0"} {
// CHECK: simulation.func private @[[ASSIGN:top\.\$override\.11]](
// CHECK-SAME: attributes {schedule.detached_controls, schedule.detached_random, schedule.prime_on_spawn

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"det.sv", 1, 1, "det.sv", 10, 10, "">, source_end_column = 10 : i64, source_end_line = 10 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 1, 1, "det.sv", 10, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"det.sv", 1, 1, "det.sv", 11, 1, "">, source_end_column = 1 : i64, source_end_line = 11 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 1, 1, "det.sv", 11, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"det.sv", 1, 8, "det.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 1, 8, "det.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"det.sv", 1, 1, "det.sv", 10, 10, "">, source_end_column = 10 : i64, source_end_line = 10 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 1, 1, "det.sv", 10, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, original_source_range = !talos.source_range<"det.sv", 2, 7, "det.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 2, 7, "det.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, original_source_range = !talos.source_range<"det.sv", 2, 12, "det.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 2, 12, "det.sv", 2, 13, "">}> {
        }
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, original_source_range = !talos.source_range<"det.sv", 2, 15, "det.sv", 2, 16, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 16 : i64, source_end_line = 2 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 2, 15, "det.sv", 2, 16, "">}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, original_source_range = !talos.source_range<"det.sv", 3, 3, "det.sv", 9, 6, "">, procedure_kind = 0 : i32, source_end_column = 6 : i64, source_end_line = 9 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 3, 3, "det.sv", 9, 6, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 9 : i64, original_source_range = !talos.source_range<"det.sv", 3, 11, "det.sv", 9, 6, "">, source_end_column = 6 : i64, source_end_line = 9 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 3, 11, "det.sv", 9, 6, "">}> {
            talos.sv.statement.list <{node_id = 10 : i64, original_source_range = !talos.source_range<"det.sv", 3, 11, "det.sv", 9, 6, "">, source_end_column = 6 : i64, source_end_line = 9 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 3, 11, "det.sv", 9, 6, "">}> {
              talos.sv.statement.procedural_assign <{is_force = false, node_id = 11 : i64, original_source_range = !talos.source_range<"det.sv", 4, 5, "det.sv", 4, 18, "">, source_end_column = 18 : i64, source_end_line = 4 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 4, 5, "det.sv", 4, 18, "">}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, original_source_range = !talos.source_range<"det.sv", 4, 12, "det.sv", 4, 17, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 17 : i64, source_end_line = 4 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 4, 12, "det.sv", 4, 17, "">}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 13 : i64, original_source_range = !talos.source_range<"det.sv", 4, 12, "det.sv", 4, 13, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 4 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 4, 12, "det.sv", 4, 13, "">}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 14 : i64, original_source_range = !talos.source_range<"det.sv", 4, 16, "det.sv", 4, 17, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 17 : i64, source_end_line = 4 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 4, 16, "det.sv", 4, 17, "">}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.concurrent_assertion <{assertion_kind = 5 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, is_procedural = true, node_id = 15 : i64, original_source_range = !talos.source_range<"det.sv", 5, 5, "det.sv", 5, 34, "">, source_end_column = 34 : i64, source_end_line = 5 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 5, 5, "det.sv", 5, 34, "">}> attributes {simulation.vpi_assertion_clock = 17 : i64, simulation.vpi_assertion_clock_origin = false} {
                talos.sv.assertion.clocking <{node_id = 16 : i64, original_source_range = !talos.source_range<"det.sv", 5, 13, "det.sv", 5, 32, "">, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 5, 13, "det.sv", 5, 32, "">}> {
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 17 : i64, original_source_range = !talos.source_range<"det.sv", 5, 15, "det.sv", 5, 26, "">, source_end_column = 26 : i64, source_end_line = 5 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 5, 15, "det.sv", 5, 26, "">}> {
                    talos.sv.expression.named_value <{node_id = 18 : i64, original_source_range = !talos.source_range<"det.sv", 5, 23, "det.sv", 5, 26, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 5 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 5, 23, "det.sv", 5, 26, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 19 : i64, original_source_range = !talos.source_range<"det.sv", 5, 28, "det.sv", 5, 32, "">, repetition_is_unbounded = false, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 5, 28, "det.sv", 5, 32, "">}> {
                    talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 20 : i64, original_source_range = !talos.source_range<"det.sv", 5, 28, "det.sv", 5, 32, "">, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 5, 28, "det.sv", 5, 32, "">}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.empty <{node_id = 21 : i64, original_source_range = !talos.source_range<"det.sv", 5, 33, "det.sv", 5, 34, "">, source_end_column = 34 : i64, source_end_line = 5 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 5, 33, "det.sv", 5, 34, "">}> {
                }
              }
              talos.sv.statement.block <{block_kind = 1 : i32, node_id = 22 : i64, original_source_range = !talos.source_range<"det.sv", 7, 7, "det.sv", 7, 16, "">, source_end_column = 16 : i64, source_end_line = 7 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 7, 7, "det.sv", 7, 16, "">}> {
                talos.sv.statement.block <{node_id = 23 : i64, original_source_range = !talos.source_range<"det.sv", 7, 7, "det.sv", 7, 16, "">, source_end_column = 16 : i64, source_end_line = 7 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 7, 7, "det.sv", 7, 16, "">}> {
                  talos.sv.statement.list <{node_id = 24 : i64, original_source_range = !talos.source_range<"det.sv", 7, 7, "det.sv", 7, 16, "">, source_end_column = 16 : i64, source_end_line = 7 : i64, source_file = "det.sv", source_range = !talos.source_range<"det.sv", 7, 7, "det.sv", 7, 16, "">}> {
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
