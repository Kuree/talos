// RUN: talos-opt %s --split-input-file --talos-sim-prepare=optimize-input-nets=true | FileCheck %s

// A variable drives m.p, which is itself the whole actual of two inputs. Each
// of the three ports only repeats a value, so each is a variable with one
// assignment. No net has to be resolved (23.3.3.2).
// CHECK-NOT: simulation.net.decl
// CHECK-DAG: simulation.storage.decl {{.*}}hierarchy "top.m.p"
// CHECK-DAG: simulation.storage.decl {{.*}}hierarchy "top.m.u.a"
// CHECK-DAG: simulation.storage.decl {{.*}}hierarchy "top.m.u.b"
// CHECK-NOT: simulation.net.decl
// CHECK: {{^// -+$}}

!word = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!pair = !talos.ranged_packed_array<1 : 0 x !word>
module {
  talos.sv.symbol.definition @leaf <{definition_kind = 0 : i32, node_id = 0 : i64}> {}
  talos.sv.symbol.definition @mid <{definition_kind = 0 : i32, node_id = 1 : i64}> {}
  talos.sv.symbol.definition @topDef <{definition_kind = 0 : i32, node_id = 2 : i64}> {}
  talos.sv.symbol.root @root <{node_id = 3 : i64}> {
    talos.sv.symbol.instance @top <{node_id = 4 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", node_id = 5 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, node_id = 6 : i64, semantic_type = !pair}> {}
        talos.sv.symbol.instance @m <{hierarchical_name = "top.m", node_id = 7 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.m.p", formal_symbol = @pp, formal_type = !pair, internal_path = "top.m.p", is_ansi = true, is_net = true, node_id = 8 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !pair}> {}
          }
          talos.sv.symbol.instance_body @mb <{hierarchical_name = "top.m", node_id = 10 : i64}> {
            talos.sv.symbol.port @pp <{direction = 0 : i32, node_id = 11 : i64}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.m.p", is_implicit = false, net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !pair}> {}
            talos.sv.symbol.instance @u <{hierarchical_name = "top.m.u", node_id = 13 : i64}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.m.u.a", formal_symbol = @pa, formal_type = !pair, internal_path = "top.m.u.a", is_ansi = true, is_net = true, node_id = 14 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.m.p", referenced_symbol = @p, semantic_type = !pair}> {}
              }
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 1 : i64, formal_path = "top.m.u.b", formal_symbol = @pb, formal_type = !pair, internal_path = "top.m.u.b", is_ansi = true, is_net = true, node_id = 16 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.m.p", referenced_symbol = @p, semantic_type = !pair}> {}
              }
              talos.sv.symbol.instance_body @ub <{hierarchical_name = "top.m.u", node_id = 18 : i64}> {
                talos.sv.symbol.port @pa <{direction = 0 : i32, node_id = 19 : i64}> {}
                talos.sv.symbol.net @a <{hierarchical_name = "top.m.u.a", is_implicit = false, net_kind = 1 : i32, node_id = 20 : i64, semantic_type = !pair}> attributes {inferred_input_net} {}
                talos.sv.symbol.port @pb <{direction = 0 : i32, node_id = 21 : i64}> {}
                talos.sv.symbol.net @b <{hierarchical_name = "top.m.u.b", is_implicit = false, net_kind = 1 : i32, node_id = 22 : i64, semantic_type = !pair}> attributes {inferred_input_net} {}
              }
            }
          }
        }
      }
    }
  }
}

// -----

// The same ports below a net share that net, without an assignment (23.3.3.7).
// CHECK-NOT: simulation.storage.decl {{.*}}hierarchy "top.m.
// CHECK: simulation.net.decl [[NET:[0-9]+]] {{.*}}hierarchy "top.v"
// CHECK-NOT: simulation.net.decl
// CHECK-DAG: simulation.port.decl {{.*}}source [[NET]] net = true {{.*}}hierarchy "top.m.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[NET]] net = true {{.*}}hierarchy "top.m.u.a"
// CHECK-DAG: simulation.port.decl {{.*}}source [[NET]] net = true {{.*}}hierarchy "top.m.u.b"
// CHECK-NOT: port_input

!word = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!pair = !talos.ranged_packed_array<1 : 0 x !word>
module {
  talos.sv.symbol.definition @leaf <{definition_kind = 0 : i32, node_id = 0 : i64}> {}
  talos.sv.symbol.definition @mid <{definition_kind = 0 : i32, node_id = 1 : i64}> {}
  talos.sv.symbol.definition @topDef <{definition_kind = 0 : i32, node_id = 2 : i64}> {}
  talos.sv.symbol.root @root <{node_id = 3 : i64}> {
    talos.sv.symbol.instance @top <{node_id = 4 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", node_id = 5 : i64}> {
        talos.sv.symbol.net @v <{hierarchical_name = "top.v", is_implicit = false, net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !pair}> {}
        talos.sv.symbol.instance @m <{hierarchical_name = "top.m", node_id = 7 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.m.p", formal_symbol = @pp, formal_type = !pair, internal_path = "top.m.p", is_ansi = true, is_net = true, node_id = 8 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !pair}> {}
          }
          talos.sv.symbol.instance_body @mb <{hierarchical_name = "top.m", node_id = 10 : i64}> {
            talos.sv.symbol.port @pp <{direction = 0 : i32, node_id = 11 : i64}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.m.p", is_implicit = false, net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !pair}> attributes {inferred_input_net} {}
            talos.sv.symbol.instance @u <{hierarchical_name = "top.m.u", node_id = 13 : i64}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.m.u.a", formal_symbol = @pa, formal_type = !pair, internal_path = "top.m.u.a", is_ansi = true, is_net = true, node_id = 14 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.m.p", referenced_symbol = @p, semantic_type = !pair}> {}
              }
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 1 : i64, formal_path = "top.m.u.b", formal_symbol = @pb, formal_type = !pair, internal_path = "top.m.u.b", is_ansi = true, is_net = true, node_id = 16 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.m.p", referenced_symbol = @p, semantic_type = !pair}> {}
              }
              talos.sv.symbol.instance_body @ub <{hierarchical_name = "top.m.u", node_id = 18 : i64}> {
                talos.sv.symbol.port @pa <{direction = 0 : i32, node_id = 19 : i64}> {}
                talos.sv.symbol.net @a <{hierarchical_name = "top.m.u.a", is_implicit = false, net_kind = 1 : i32, node_id = 20 : i64, semantic_type = !pair}> {}
                talos.sv.symbol.port @pb <{direction = 0 : i32, node_id = 21 : i64}> {}
                talos.sv.symbol.net @b <{hierarchical_name = "top.m.u.b", is_implicit = false, net_kind = 1 : i32, node_id = 22 : i64, semantic_type = !pair}> {}
              }
            }
          }
        }
      }
    }
  }
}
