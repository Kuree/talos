// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 24.3.1 gives a concurrent assertion the same scheduling in
// program and design code. Its synthetic monitor evaluates in Observed and is
// not a program process; the assertion action is separately run in Reactive.

module {
  talos.sv.symbol.definition @s0.p <{definition_kind = 2 : i32, hierarchical_name = "p", name = "p", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.p <{hierarchical_name = "p", is_uninstantiated = false, name = "p", node_id = 3 : i64, referenced_path = "p", referenced_symbol = @s0.p}> {
      talos.sv.symbol.instance_body @s4.p <{hierarchical_name = "p", name = "p", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "p.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "p", node_id = 6 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = false, node_id = 7 : i64}> {
            talos.sv.assertion.clocking <{node_id = 8 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 9 : i64}> {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "p.clk", referenced_symbol = @s1.$root::@s3.p::@s4.p::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = true, node_id = 11 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.block <{block_kind = 3 : i32, node_id = 13 : i64}> {
              talos.sv.statement.empty <{node_id = 14 : i64}> {}
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0.fork.7.0.1.fork.13.0.0(
// CHECK-SAME: home_region = 10 : i32
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: domain = 0 : i32
// CHECK-SAME: home_region = 8 : i32
// CHECK-NOT: schedule.program_owner_id
// CHECK: simulation.suspend.edge posedge
// CHECK-SAME: resume_region = 8 : i32
// CHECK-NOT: talos.sv.
