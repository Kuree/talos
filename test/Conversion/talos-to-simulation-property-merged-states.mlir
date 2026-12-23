// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The limit of 256 states of a property counts those that differ (IEEE 1800-2023
// F.5). Most of the states of this one are found several times, as the negation of a
// four-state operand is a Boolean of its own (11.4.7). There remain 35.
//
//   module top;
//     bit clk; logic a, b, c;
//     assert property (@(posedge clk) (b[->1:$]) #=# ((b ##1 b[=2]) |=> a[->1]));
//   endmodule

!t0 = !talos.integral<1, false, true, 0 : 0, logic>
!t1 = !talos.integral<1, false, false, 0 : 0, bit>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, source_range = !talos.source_range<"m3.sv", 1, 1, "m3.sv", 4, 10, "">}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, source_range = !talos.source_range<"m3.sv", 1, 1, "m3.sv", 5, 1, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top, source_range = !talos.source_range<"m3.sv", 1, 8, "m3.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, source_range = !talos.source_range<"m3.sv", 1, 1, "m3.sv", 4, 10, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !t1, source_range = !talos.source_range<"m3.sv", 2, 7, "m3.sv", 2, 10, "">}> {}
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !t0, source_range = !talos.source_range<"m3.sv", 2, 18, "m3.sv", 2, 19, "">}> {}
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !t0, source_range = !talos.source_range<"m3.sv", 2, 21, "m3.sv", 2, 22, "">}> {}
        talos.sv.symbol.variable @s8.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 8 : i64, semantic_type = !t0, source_range = !talos.source_range<"m3.sv", 2, 24, "m3.sv", 2, 25, "">}> {}
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 2 : i32, source_range = !talos.source_range<"m3.sv", 3, 3, "m3.sv", 3, 78, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 10 : i64, source_range = !talos.source_range<"m3.sv", 3, 3, "m3.sv", 3, 78, "">}> {
            talos.sv.assertion.clocking <{node_id = 11 : i64, source_range = !talos.source_range<"m3.sv", 3, 20, "m3.sv", 3, 76, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 12 : i64, source_range = !talos.source_range<"m3.sv", 3, 22, "m3.sv", 3, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !t1, source_range = !talos.source_range<"m3.sv", 3, 30, "m3.sv", 3, 33, "">}> {}
              }
              talos.sv.assertion.binary <{node_id = 14 : i64, operator_kind = 14 : i32, source_range = !talos.source_range<"m3.sv", 3, 35, "m3.sv", 3, 76, "">}> {
                talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 15 : i64, repetition_is_unbounded = true, repetition_kind = 2 : i32, repetition_min = 1 : i64, source_range = !talos.source_range<"m3.sv", 3, 35, "m3.sv", 3, 45, "">}> {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !t0, source_range = !talos.source_range<"m3.sv", 3, 36, "m3.sv", 3, 37, "">}> {}
                }
                talos.sv.assertion.binary <{node_id = 17 : i64, operator_kind = 12 : i32, source_range = !talos.source_range<"m3.sv", 3, 50, "m3.sv", 3, 76, "">}> {
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64, source_range = !talos.source_range<"m3.sv", 3, 56, "m3.sv", 3, 57, "">}], node_id = 18 : i64, source_range = !talos.source_range<"m3.sv", 3, 51, "m3.sv", 3, 64, "">}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 19 : i64, repetition_is_unbounded = false, source_range = !talos.source_range<"m3.sv", 3, 52, "m3.sv", 3, 53, "">}> {
                      talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !t0, source_range = !talos.source_range<"m3.sv", 3, 52, "m3.sv", 3, 53, "">}> {}
                    }
                    talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 21 : i64, repetition_is_unbounded = false, repetition_kind = 1 : i32, repetition_max = 2 : i64, repetition_min = 2 : i64, source_range = !talos.source_range<"m3.sv", 3, 58, "m3.sv", 3, 63, "">}> {
                      talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !t0, source_range = !talos.source_range<"m3.sv", 3, 58, "m3.sv", 3, 59, "">}> {}
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 23 : i64, repetition_is_unbounded = false, repetition_kind = 2 : i32, repetition_max = 1 : i64, repetition_min = 1 : i64, source_range = !talos.source_range<"m3.sv", 3, 69, "m3.sv", 3, 75, "">}> {
                    talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !t0, source_range = !talos.source_range<"m3.sv", 3, 69, "m3.sv", 3, 70, "">}> {}
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 25 : i64, source_range = !talos.source_range<"m3.sv", 3, 77, "m3.sv", 3, 78, "">}> {}
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.edge posedge %arg1 to ^bb2({{.*}} : !simulation.ref<i64>{{(, i64){35}\)}} <{
