// REQUIRES: z3
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' -o /dev/null

// A constant-false property never matches, so every clock tick reports a
// failure: the monitor is one posedge loop that spawns the report each pass.
// CHECK-LABEL: simulation.func private @unit_0.fork
// CHECK: simulation.bytes.constant "ERROR:{{.*}}concurrent assertion failed."
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.edge posedge
// CHECK: simulation.spawn @unit_0.fork

// IEEE 1800-2017 16.7: a single Boolean expression matches at a clock tick
// provided the expression evaluates to true at that tick. A constant-false
// expression is a well-formed sequence that simply never matches, so the
// assertion must still compile into an ordinary bounded monitor.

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
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 7 : i64}> {
            talos.sv.assertion.clocking <{node_id = 8 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 9 : i64}> {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = true, node_id = 11 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
      }
    }
  }
}
