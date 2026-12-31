// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// Two descriptions of one connection. Either direction gives the same
// resolution and delay (23.3.3.7).
// CHECK-COUNT-2: simulation.net.decl {{.*}}propagation_delays = array<i64: 5, 5, 5>
// CHECK: simulation.net.connect.decl 0 {{.*}} 0[0] to 1[0] width 1
// CHECK-NOT: simulation.net.connect.decl

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @topDef <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @topDef}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.instance @u <{hierarchical_name = "top.u", is_uninstantiated = false, name = "u", node_id = 5 : i64, referenced_path = "leaf", referenced_symbol = @leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u.p", formal_symbol = @pp, formal_type = !logic, internal_path = "top.u.p", internal_symbol = @p, is_ansi = true, is_net = true, node_id = 6 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.hierarchical_value <{node_id = 7 : i64, referenced_path = "top.u.q", referenced_symbol = @q, semantic_type = !logic}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "q", formal_ordinal = 1 : i64, formal_path = "top.u.q", formal_symbol = @pq, formal_type = !logic, internal_path = "top.u.q", internal_symbol = @q, is_ansi = true, is_net = true, node_id = 8 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.hierarchical_value <{node_id = 9 : i64, referenced_path = "top.u.p", referenced_symbol = @p, semantic_type = !logic}> {}
          }
          talos.sv.symbol.instance_body @ub <{hierarchical_name = "top.u", name = "leaf", node_id = 10 : i64}> {
            talos.sv.symbol.port @pp <{direction = 2 : i32, hierarchical_name = "top.u.p", name = "p", node_id = 11 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.net @p <{delay_fs = array<i64: 5000000>, hierarchical_name = "top.u.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.port @pq <{direction = 2 : i32, hierarchical_name = "top.u.q", name = "q", node_id = 13 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.net @q <{delay_fs = array<i64: 5000000>, hierarchical_name = "top.u.q", is_implicit = false, name = "q", net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !logic}> {}
          }
        }
      }
    }
  }
}
