// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The copies of a replication stay one operation, also where a select cuts the
// first and the last copy (IEEE 1800-2023 11.4.12.1, 11.5.1):
//   modport m(input .p({64{a}}));   always_comb y = x.p[110:11];

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[LOAD:.*]] = simulation.ref.load %arg1
// CHECK: %[[BITS:.*]] = simulation.packed.flatten %[[LOAD]]
// CHECK: %[[LOW:.*]] = simulation.logic.extract %[[BITS]] from 0
// CHECK: %[[COPIES:.*]] = simulation.logic.replicate %[[BITS]] times 49
// CHECK: %[[HIGH:.*]] = simulation.logic.extract %[[BITS]] from 1
// CHECK: simulation.logic.concat %[[LOW]], %[[COPIES]], %[[HIGH]] :

!int = !talos.integral<32, true, false, 31 : 0, int>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.bus <{definition_kind = 1 : i32, node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.sink <{definition_kind = 0 : i32, node_id = 1 : i64}> {}
  talos.sv.symbol.definition @s2.top <{definition_kind = 0 : i32, node_id = 2 : i64}> {}
  talos.sv.symbol.root @s3.$root <{node_id = 3 : i64}> {
    talos.sv.symbol.instance @s5.top <{node_id = 5 : i64}> {
      talos.sv.symbol.instance_body @s6.top <{name = "top", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s7.i <{node_id = 7 : i64, referenced_symbol = @s0.bus}> {
          talos.sv.symbol.instance_body @s8.bus <{name = "bus", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.variable @s9.a <{hierarchical_name = "top.i.a", lifetime = 1 : i32, node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !logic>}> {}
            talos.sv.symbol.modport @s10.m <{name = "m", node_id = 10 : i64}> {
              talos.sv.symbol.modport_port @s11.p <{node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<127 : 0 x !logic>}> {
                talos.sv.expression.replication <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<127 : 0 x !logic>}> attributes {is_signed = false} {
                  talos.sv.expression.integer_literal <{constant_value = "64", node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.concatenation <{node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !logic>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.i.a", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s9.a, semantic_type = !talos.ranged_packed_array<1 : 0 x !logic>}> attributes {is_signed = false} {}
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s12.s <{node_id = 16 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 0 : i64, formal_path = "top.s.x", formal_symbol = @s3.$root::@s5.top::@s6.top::@s12.s::@s13.sink::@s14.x, formal_type = !talos.untyped, is_ansi = false, is_net = false, node_id = 17 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.arbitrary_symbol <{node_id = 18 : i64, referenced_path = "top.i", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i, semantic_type = !talos.virtual_interface<@s3.$root::@s6.top::@s7.i, "">}> attributes {is_signed = false} {}
          }
          talos.sv.symbol.instance_body @s13.sink <{name = "sink", node_id = 19 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.interface_port @s14.x <{node_id = 20 : i64}> {}
            talos.sv.symbol.variable @s15.y <{hierarchical_name = "top.s.y", lifetime = 1 : i32, node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<99 : 0 x !logic>}> {}
            talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top.s", node_id = 22 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !talos.ranged_packed_array<99 : 0 x !logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.s.y", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s12.s::@s13.sink::@s15.y, semantic_type = !talos.ranged_packed_array<99 : 0 x !logic>}> attributes {is_signed = false} {}
                  talos.sv.expression.range_select <{node_id = 26 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<110 : 11 x !logic>}> attributes {is_signed = false} {
                    talos.sv.expression.hierarchical_value <{node_id = 27 : i64, referenced_path = "top.i.m.p", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s10.m::@s11.p, semantic_type = !talos.ranged_packed_array<127 : 0 x !logic>}> attributes {is_signed = false} {}
                    talos.sv.expression.integer_literal <{constant_value = "110", node_id = 28 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "11", node_id = 29 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
