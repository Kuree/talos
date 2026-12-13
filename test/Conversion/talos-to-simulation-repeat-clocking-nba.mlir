// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s6.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.clocking_block @s7.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 7 : i64}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, has_timing_control = true, node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.timing.repeated_event <{node_id = 12 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
                talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 14 : i64}> {
                  talos.sv.expression.arbitrary_symbol <{node_id = 15 : i64, referenced_path = "top.cb", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.cb, semantic_type = !talos.void}> attributes {clocking_block_event, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk} {}
                }
              }
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            }
          }
        }
      }
    }
  }
}

// The deferred NBA needs the underlying clock even though the wait names cb.
// CHECK-LABEL: simulation.func private @{{.*nba_event.*}}(
// CHECK: simulation.nba.enqueue
// CHECK: simulation.clocking_block_event.pending posedge %[[CLOCK:[a-z0-9]+]]
// CHECK: arith.subi
// CHECK: simulation.suspend.edge posedge %[[CLOCK]] to {{.*}}resume_region = 9
