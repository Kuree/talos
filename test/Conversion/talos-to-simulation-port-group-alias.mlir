// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s
// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=false | FileCheck %s

// The switch on tap reaches the port through both alias middle[1] = tap
// and alias src = middle (10.11). It needs the two sides of the port.
// CHECK-DAG: simulation.net.decl {{.*}}hierarchy "top.src"
// CHECK-DAG: simulation.net.decl {{.*}}hierarchy "top.u.p"

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!pair = !talos.ranged_packed_array<1 : 0 x !logic>
module {
  talos.sv.symbol.definition @leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @topDef <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @topDef}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.net @src <{hierarchical_name = "top.src", is_implicit = false, name = "src", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !pair}> {}
        talos.sv.symbol.net @middle <{hierarchical_name = "top.middle", is_implicit = false, name = "middle", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !pair}> {}
        talos.sv.symbol.net @tap <{hierarchical_name = "top.tap", is_implicit = false, name = "tap", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.net @other <{hierarchical_name = "top.other", is_implicit = false, name = "other", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.instance @u <{hierarchical_name = "top.u", is_uninstantiated = false, name = "u", node_id = 9 : i64, referenced_path = "leaf", referenced_symbol = @leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u.p", formal_symbol = @pp, formal_type = !pair, internal_path = "top.u.p", internal_symbol = @p, is_ansi = true, is_net = true, node_id = 10 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.src", referenced_symbol = @src, semantic_type = !pair}> {}
          }
          talos.sv.symbol.instance_body @ub <{hierarchical_name = "top.u", name = "leaf", node_id = 12 : i64}> {
            talos.sv.symbol.port @pp <{direction = 0 : i32, hierarchical_name = "top.u.p", name = "p", node_id = 13 : i64, semantic_type = !pair}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.u.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !pair}> attributes {inferred_input_net} {}
          }
        }
        talos.sv.symbol.net_alias @whole <{hierarchical_name = "top", node_id = 15 : i64}> {
          talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.src", referenced_symbol = @src, semantic_type = !pair}> {}
          talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.middle", referenced_symbol = @middle, semantic_type = !pair}> {}
        }
        talos.sv.symbol.net_alias @part <{hierarchical_name = "top", node_id = 18 : i64}> {
          talos.sv.expression.element_select <{node_id = 19 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.middle", referenced_symbol = @middle, semantic_type = !pair}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
          talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.tap", referenced_symbol = @tap, semantic_type = !logic}> {}
        }
        talos.sv.symbol.primitive_instance @sw <{hierarchical_name = "top", node_id = 23 : i64}> attributes {primitive_name = "tran"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.tap", referenced_symbol = @tap, semantic_type = !logic}> {}
            talos.sv.expression.empty_argument <{node_id = 26 : i64, semantic_type = !logic}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.other", referenced_symbol = @other, semantic_type = !logic}> {}
            talos.sv.expression.empty_argument <{node_id = 29 : i64, semantic_type = !logic}> {}
          }
        }
      }
    }
  }
}
