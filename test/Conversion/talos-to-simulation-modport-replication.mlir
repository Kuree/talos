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
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.bus <{definition_kind = 1 : i32, hierarchical_name = "bus", name = "bus", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {}
  talos.sv.symbol.definition @s1.sink <{definition_kind = 0 : i32, hierarchical_name = "sink", name = "sink", node_id = 1 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {}
  talos.sv.symbol.definition @s2.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 2 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {}
  talos.sv.symbol.root @s3.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.compilation_unit @s4 <{hierarchical_name = "$unit", node_id = 4 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s2.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.instance @s7.i <{hierarchical_name = "top.i", is_uninstantiated = false, name = "i", node_id = 7 : i64, referenced_path = "bus", referenced_symbol = @s0.bus}> {
          talos.sv.symbol.instance_body @s8.bus <{hierarchical_name = "top.i", name = "bus", node_id = 8 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "bus", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s3.$root::@s6.top::@s7.i, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.variable @s9.a <{hierarchical_name = "top.i.a", lifetime = 1 : i32, name = "a", node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !logic>}> {}
            talos.sv.symbol.modport @s10.m <{hierarchical_name = "top.i.m", name = "m", node_id = 10 : i64}> {
              talos.sv.symbol.modport_port @s11.p <{hierarchical_name = "top.i.m.p", name = "p", node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<127 : 0 x !logic>}> attributes {direction = 0 : i32, modport_explicit_connection} {
                talos.sv.expression.replication <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<127 : 0 x !logic>}> attributes {is_signed = false} {
                  talos.sv.expression.integer_literal <{constant_value = "64", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.concatenation <{node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !logic>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.i.a", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s9.a, semantic_type = !talos.ranged_packed_array<1 : 0 x !logic>}> attributes {is_signed = false} {}
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s12.s <{hierarchical_name = "top.s", is_uninstantiated = false, name = "s", node_id = 16 : i64, referenced_path = "sink", referenced_symbol = @s1.sink}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "x", formal_ordinal = 0 : i64, formal_path = "top.s.x", formal_symbol = @s3.$root::@s5.top::@s6.top::@s12.s::@s13.sink::@s14.x, formal_type = !talos.untyped, interface_instance_path = "top.i", interface_instance_symbol = @s3.$root::@s5.top::@s6.top::@s7.i, interface_shape = array<i64>, is_ansi = false, is_net = false, node_id = 17 : i64, provenance = 0 : i32, selected_modport = "m"}> {} {
            talos.sv.expression.arbitrary_symbol <{node_id = 18 : i64, referenced_path = "top.i", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i, semantic_type = !talos.virtual_interface<@s3.$root::@s6.top::@s7.i, "">}> attributes {is_signed = false} {}
          }
          talos.sv.symbol.instance_body @s13.sink <{hierarchical_name = "top.s", name = "sink", node_id = 19 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "sink", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
            talos.sv.symbol.interface_port @s14.x <{hierarchical_name = "top.s.x", name = "x", node_id = 20 : i64}> {}
            talos.sv.symbol.variable @s15.y <{hierarchical_name = "top.s.y", lifetime = 1 : i32, name = "y", node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<99 : 0 x !logic>}> {}
            talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top.s", node_id = 22 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !talos.ranged_packed_array<99 : 0 x !logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.s.y", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s12.s::@s13.sink::@s15.y, semantic_type = !talos.ranged_packed_array<99 : 0 x !logic>}> attributes {is_signed = false} {}
                  talos.sv.expression.range_select <{node_id = 26 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<110 : 11 x !logic>}> attributes {is_signed = false} {
                    talos.sv.expression.hierarchical_value <{node_id = 27 : i64, referenced_path = "top.i.m.p", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.bus::@s10.m::@s11.p, semantic_type = !talos.ranged_packed_array<127 : 0 x !logic>}> attributes {is_signed = false} {}
                    talos.sv.expression.integer_literal <{constant_value = "110", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "11", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !int}> attributes {is_signed = true} {}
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
