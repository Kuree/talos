// RUN: talos-opt %s --split-input-file --talos-sim-prepare=optimize-input-nets=true | FileCheck %s

// A read of h.p and a wait on h.q each need a net in every instance
// (25.9). The handle never selects r.
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.x.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.x.q"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "top.x.r"

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!bus = !talos.virtual_interface<@x, "">
module {
  talos.sv.symbol.definition @bus <{definition_kind = 1 : i32, hierarchical_name = "bus", name = "bus", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @topDef <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @topDef}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.instance @x <{hierarchical_name = "top.x", is_uninstantiated = false, name = "x", node_id = 6 : i64, referenced_path = "bus", referenced_symbol = @bus}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.x.p", formal_symbol = @pp, formal_type = !logic, internal_path = "top.x.p", internal_symbol = @p, is_ansi = true, is_net = true, node_id = 7 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !logic}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "q", formal_ordinal = 1 : i64, formal_path = "top.x.q", formal_symbol = @pq, formal_type = !logic, internal_path = "top.x.q", internal_symbol = @q, is_ansi = true, is_net = true, node_id = 9 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !logic}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "r", formal_ordinal = 2 : i64, formal_path = "top.x.r", formal_symbol = @pr, formal_type = !logic, internal_path = "top.x.r", internal_symbol = @r, is_ansi = true, is_net = true, node_id = 11 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !logic}> {}
          }
          talos.sv.symbol.instance_body @ib <{hierarchical_name = "top.x", name = "bus", node_id = 13 : i64}> attributes {virtual_interface_identity = @x} {
            talos.sv.symbol.port @pp <{direction = 0 : i32, hierarchical_name = "top.x.p", name = "p", node_id = 14 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.x.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 15 : i64, semantic_type = !logic}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @pq <{direction = 0 : i32, hierarchical_name = "top.x.q", name = "q", node_id = 16 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.net @q <{hierarchical_name = "top.x.q", is_implicit = false, name = "q", net_kind = 1 : i32, node_id = 17 : i64, semantic_type = !logic}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @pr <{direction = 0 : i32, hierarchical_name = "top.x.r", name = "r", node_id = 18 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.net @r <{hierarchical_name = "top.x.r", is_implicit = false, name = "r", net_kind = 1 : i32, node_id = 19 : i64, semantic_type = !logic}> attributes {inferred_input_net} {}
          }
        }
        talos.sv.symbol.variable @h <{hierarchical_name = "top.h", lifetime = 1 : i32, name = "h", node_id = 20 : i64, semantic_type = !bus}> {}
        talos.sv.symbol.variable @sample <{hierarchical_name = "top.sample", lifetime = 1 : i32, name = "sample", node_id = 21 : i64, semantic_type = !logic}> {
          talos.sv.expression.member_access <{node_id = 22 : i64, referenced_path = "top.x.p", referenced_symbol = @p, semantic_type = !logic}> attributes {member_name = "p"} {
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.h", referenced_symbol = @h, semantic_type = !bus}> {}
          }
        }
        talos.sv.symbol.procedural_block @waiter <{hierarchical_name = "top", node_id = 24 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.timed <{node_id = 25 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 26 : i64}> {
              talos.sv.expression.member_access <{node_id = 27 : i64, referenced_path = "top.x.q", referenced_symbol = @q, semantic_type = !logic}> attributes {member_name = "q"} {
                talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.h", referenced_symbol = @h, semantic_type = !bus}> {}
              }
            }
            talos.sv.statement.empty <{node_id = 29 : i64}> {}
          }
        }
      }
    }
  }
}

// -----

// Only the interface type is present. Without a concrete target even the
// unrelated input keeps a net.
// CHECK: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.i"

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!handle = !talos.virtual_interface<@bus, "">
module {
  talos.sv.symbol.definition @topDef <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @topDef}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.instance_body @bus <{hierarchical_name = "top.bus", name = "bus", node_id = 5 : i64}> attributes {is_virtual_interface_type_instance = true, virtual_interface_identity = @bus} {
          talos.sv.symbol.net @p <{hierarchical_name = "top.bus.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !bit}> {}
        }
        talos.sv.symbol.variable @h <{hierarchical_name = "top.h", lifetime = 1 : i32, name = "h", node_id = 7 : i64, semantic_type = !handle}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 8 : i64, semantic_type = !bit}> {
          talos.sv.expression.member_access <{node_id = 9 : i64, referenced_path = "top.bus.p", referenced_symbol = @p, semantic_type = !bit}> attributes {member_name = "p"} {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.h", referenced_symbol = @h, semantic_type = !handle}> {}
          }
        }
        talos.sv.symbol.instance @u <{hierarchical_name = "top.u", is_uninstantiated = false, name = "u", node_id = 11 : i64, referenced_path = "leaf", referenced_symbol = @leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "i", formal_ordinal = 0 : i64, formal_path = "top.u.i", formal_symbol = @pi, formal_type = !bit, internal_path = "top.u.i", internal_symbol = @i, is_ansi = true, is_net = true, node_id = 12 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !bit}> {}
          }
          talos.sv.symbol.instance_body @ub <{hierarchical_name = "top.u", name = "leaf", node_id = 14 : i64}> {
            talos.sv.symbol.port @pi <{direction = 0 : i32, hierarchical_name = "top.u.i", name = "i", node_id = 15 : i64, semantic_type = !bit}> {}
            talos.sv.symbol.net @i <{hierarchical_name = "top.u.i", is_implicit = false, name = "i", net_kind = 1 : i32, node_id = 16 : i64, semantic_type = !bit}> attributes {inferred_input_net} {}
          }
        }
      }
    }
  }
}
