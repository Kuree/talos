// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s --implicit-check-not=simulation.net.connect.decl

// A net connection cannot do an input assignment's state conversion
// (6.11.2, 23.3.3). Check a cast back to logic, an array of packed
// structures, and a concatenation with a two-state union in its high bits.
// CHECK-DAG: simulation.code_unit.decl {{.*}}port_input hierarchy "top.u.$port_connection_0"
// CHECK-DAG: simulation.code_unit.decl {{.*}}port_input hierarchy "top.u.$port_connection_1"
// CHECK-DAG: simulation.code_unit.decl {{.*}}port_input hierarchy "top.u.$port_connection_2"

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!word = !talos.ranged_packed_array<64 : 0 x !logic>
!bits = !talos.ranged_packed_array<64 : 0 x !bit>
!record = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 65, 65, 65, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !word}]>
!rows = !talos.ranged_unpacked_array<0 : 1 x !record>
!converted = !talos.ranged_unpacked_array<0 : 1 x !bits>
!choice = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 65, 65, 65, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !bits}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !bits}]>
!pair = !talos.ranged_packed_array<1 : 0 x !word>
module {
  talos.sv.symbol.definition @leaf <{definition_kind = 0 : i32, node_id = 0 : i64}> {}
  talos.sv.symbol.definition @topDef <{definition_kind = 0 : i32, node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{node_id = 2 : i64}> {
    talos.sv.symbol.instance @top <{node_id = 3 : i64}> {
      talos.sv.symbol.instance_body @body <{name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.net @n <{is_implicit = false, name = "n", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.net @x <{is_implicit = false, name = "x", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !rows}> {}
        talos.sv.symbol.net @hi <{hierarchical_name = "top.hi", is_implicit = false, net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !choice}> {}
        talos.sv.symbol.net @lo <{hierarchical_name = "top.lo", is_implicit = false, net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !word}> {}
        talos.sv.symbol.instance @u <{hierarchical_name = "top.u", node_id = 9 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.u.p", formal_symbol = @pp, formal_type = !logic, internal_path = "top.u.p", is_ansi = true, is_net = true, node_id = 10 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.conversion <{node_id = 11 : i64, semantic_type = !logic}> {
              talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.n", referenced_symbol = @n, semantic_type = !logic}> {}
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 1 : i64, formal_path = "top.u.q", formal_symbol = @pq, formal_type = !converted, internal_path = "top.u.q", is_ansi = true, is_net = true, node_id = 14 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.conversion <{node_id = 15 : i64, semantic_type = !converted}> {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.x", referenced_symbol = @x, semantic_type = !rows}> {}
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 2 : i64, formal_path = "top.u.r", formal_symbol = @pr, formal_type = !pair, internal_path = "top.u.r", is_ansi = true, is_net = true, node_id = 17 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.concatenation <{node_id = 18 : i64, semantic_type = !pair}> {
              talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.hi", referenced_symbol = @hi, semantic_type = !choice}> {}
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.lo", referenced_symbol = @lo, semantic_type = !word}> {}
            }
          }
          talos.sv.symbol.instance_body @ub <{name = "leaf", node_id = 21 : i64}> {
            talos.sv.symbol.port @pp <{direction = 0 : i32, node_id = 22 : i64}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.u.p", is_implicit = false, net_kind = 1 : i32, node_id = 23 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.port @pq <{direction = 0 : i32, node_id = 24 : i64}> {}
            talos.sv.symbol.net @q <{hierarchical_name = "top.u.q", is_implicit = false, net_kind = 1 : i32, node_id = 25 : i64, semantic_type = !converted}> {}
            talos.sv.symbol.port @pr <{direction = 0 : i32, node_id = 26 : i64}> {}
            talos.sv.symbol.net @r <{hierarchical_name = "top.u.r", is_implicit = false, net_kind = 1 : i32, node_id = 27 : i64, semantic_type = !pair}> {}
          }
        }
      }
    }
  }
}
