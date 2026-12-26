// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A matured procedural assertion starts this step only for a leading
// clock occurrence. A vector posedge watches bit zero (9.4.2, 16.14.6).
// CHECK: simulation.clocking_output.current posedge %{{.*}} width 1 descriptors [0]
// CHECK: simulation.suspend.edge posedge

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!vec = !talos.ranged_packed_array<7 : 0 x !bit>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 4 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.variable @ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, is_procedural = true, node_id = 7 : i64}> {
            talos.sv.assertion.clocking <{node_id = 8 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 9 : i64}> {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.clk", referenced_symbol = @root::@top::@body::@clk, semantic_type = !vec}> {}
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 11 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.ok", referenced_symbol = @root::@top::@body::@ok, semantic_type = !bit}> {}
              }
            }
          }
        }
      }
    }
  }
}
