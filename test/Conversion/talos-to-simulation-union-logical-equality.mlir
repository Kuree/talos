// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 11.4.5: when x or z bits make `==` ambiguous, its result is
// 1'bx. A union member holding such bits compares as 4-state: tags are exact,
// a tagged union compares its active member, and an untagged union is the
// 4-state conjunction of its members.
//
//   typedef union tagged { int i; logic [11:0] w; } u_t;
//   typedef union { logic [11:0] w; bit [11:0] b; } v_t;
//   u_t x, y;  v_t p, q;  logic r, s;
//   initial r = x == y;
//   initial s = p == q;

!t2 = !talos.integral<1, false, true, 0 : 0, logic>
!t1 = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 32, 32, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "w", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<11 : 0 x !t2>}]>
!t0 = !talos.source_aggregate<"$unit", false, true, false, false, false, false, 0, 12, 12, 0, [{name = "w", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<11 : 0 x !t2>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}]>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.type_alias @s3.u_t <{hierarchical_name = "u_t", name = "u_t", node_id = 3 : i64, semantic_type = !t1}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.u_t], path = array<i64>}]} {
      }
      talos.sv.type.type_alias @s4.v_t <{hierarchical_name = "v_t", name = "v_t", node_id = 4 : i64, semantic_type = !t0}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.v_t], path = array<i64>}]} {
      }
    }
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s7.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 7 : i64, semantic_type = !t1}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.u_t], path = array<i64>}]} {
        }
        talos.sv.symbol.variable @s8.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 8 : i64, semantic_type = !t1}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.u_t], path = array<i64>}]} {
        }
        talos.sv.symbol.variable @s9.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 9 : i64, semantic_type = !t0}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.v_t], path = array<i64>}]} {
        }
        talos.sv.symbol.variable @s10.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 10 : i64, semantic_type = !t0}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.v_t], path = array<i64>}]} {
        }
        talos.sv.symbol.variable @s11.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 11 : i64, semantic_type = !t2}> {
        }
        talos.sv.symbol.variable @s12.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 12 : i64, semantic_type = !t2}> {
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !t2}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s11.r, semantic_type = !t2}> attributes {is_signed = false} {
              }
              talos.sv.expression.binary_op <{node_id = 17 : i64, operator_kind = 9 : i32, semantic_type = !t2}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s7.x, semantic_type = !t1}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.u_t], path = array<i64>}]} {
                }
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s8.y, semantic_type = !t1}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.u_t], path = array<i64>}]} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !t2}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s12.s, semantic_type = !t2}> attributes {is_signed = false} {
              }
              talos.sv.expression.binary_op <{node_id = 24 : i64, operator_kind = 9 : i32, semantic_type = !t2}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s9.p, semantic_type = !t0}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.v_t], path = array<i64>}]} {
                }
                talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s10.q, semantic_type = !t0}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.v_t], path = array<i64>}]} {
                }
              }
            }
          }
        }
      }
    }
  }
}


// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[UNEQUAL:.*]] = simulation.logic.constant false, false
// CHECK: cf.cond_br %{{.*}}, ^{{bb[0-9]+}}, ^[[DONE:bb[0-9]+]](%[[UNEQUAL]] : !simulation.logic<1>)
// CHECK: ^[[DONE]](%[[RESULT:.*]]: !simulation.logic<1>):
// CHECK-NEXT: simulation.ref.store %[[RESULT]]
// CHECK: %[[MEMBER:.*]] = simulation.logic.compare eq
// CHECK-NEXT: cf.br ^[[DONE]](%[[MEMBER]] : !simulation.logic<1>)

// CHECK-LABEL: simulation.func private @unit_1
// CHECK: %[[LOGIC:.*]] = simulation.logic.compare eq
// CHECK: %[[BITS:.*]] = simulation.logic.from_bits
// CHECK-NEXT: %[[BOTH:.*]] = simulation.logic.binary and %[[LOGIC]], %[[BITS]]
// CHECK-NEXT: simulation.ref.store %[[BOTH]]
