// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 22.9 requires `unconnected_drive to provide an implicit
// pull value for otherwise unconnected module input ports.
module {
  talos.sv.symbol.definition @s0.unconnected_drive_top <{definition_kind = 0 : i32, hierarchical_name = "unconnected_drive_top", name = "unconnected_drive_top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.unconnected_drive_child <{definition_kind = 0 : i32, hierarchical_name = "unconnected_drive_child", name = "unconnected_drive_child", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> {
    }
    talos.sv.symbol.instance @s4.unconnected_drive_top <{hierarchical_name = "unconnected_drive_top", is_uninstantiated = false, name = "unconnected_drive_top", node_id = 4 : i64, referenced_path = "unconnected_drive_top", referenced_symbol = @s0.unconnected_drive_top}> {
      talos.sv.symbol.instance_body @s5.unconnected_drive_top <{hierarchical_name = "unconnected_drive_top", name = "unconnected_drive_top", node_id = 5 : i64}> {
        talos.sv.symbol.instance @s6.child <{hierarchical_name = "unconnected_drive_top.child", is_uninstantiated = false, name = "child", node_id = 6 : i64, referenced_path = "unconnected_drive_child", referenced_symbol = @s1.unconnected_drive_child}> {
          talos.sv.port.connection <{actual_is_constant = true, direction = 0 : i32, formal_name = "pull0", formal_ordinal = 0 : i64, formal_path = "unconnected_drive_top.child.pull0", formal_symbol = @s2.$root::@s4.unconnected_drive_top::@s5.unconnected_drive_top::@s6.child::@s7.unconnected_drive_child::@s8.pull0, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "unconnected_drive_top.child.pull0", internal_symbol = @s2.$root::@s4.unconnected_drive_top::@s5.unconnected_drive_top::@s6.child::@s7.unconnected_drive_child::@s9.pull0, is_ansi = true, is_net = true, node_id = 7 : i64, provenance = 4 : i32, unconnected_drive_value = false}> {
          } {
          }
          talos.sv.port.connection <{actual_is_constant = true, direction = 0 : i32, formal_name = "pull1", formal_ordinal = 1 : i64, formal_path = "unconnected_drive_top.child.pull1", formal_symbol = @s2.$root::@s4.unconnected_drive_top::@s5.unconnected_drive_top::@s6.child::@s7.unconnected_drive_child::@s10.pull1, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "unconnected_drive_top.child.pull1", internal_symbol = @s2.$root::@s4.unconnected_drive_top::@s5.unconnected_drive_top::@s6.child::@s7.unconnected_drive_child::@s11.pull1, is_ansi = true, is_net = true, node_id = 8 : i64, provenance = 4 : i32, unconnected_drive_value = true}> {
          } {
          }
          talos.sv.symbol.instance_body @s7.unconnected_drive_child <{hierarchical_name = "unconnected_drive_top.child", name = "unconnected_drive_child", node_id = 9 : i64}> {
            talos.sv.symbol.port @s8.pull0 <{direction = 0 : i32, hierarchical_name = "unconnected_drive_top.child.pull0", name = "pull0", node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s9.pull0 <{hierarchical_name = "unconnected_drive_top.child.pull0", is_implicit = false, name = "pull0", net_kind = 1 : i32, node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.port @s10.pull1 <{direction = 0 : i32, hierarchical_name = "unconnected_drive_top.child.pull1", name = "pull1", node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s11.pull1 <{hierarchical_name = "unconnected_drive_top.child.pull1", is_implicit = false, name = "pull1", net_kind = 1 : i32, node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
        }
      }
    }
  }
}

// CHECK-DAG: simulation.code_unit.decl {{[0-9]+}} in {{[0-9]+}} port_initialize hierarchy "unconnected_drive_top.child.$port_connection_0"
// CHECK-DAG: simulation.code_unit.decl {{[0-9]+}} in {{[0-9]+}} port_initialize hierarchy "unconnected_drive_top.child.$port_connection_1"
// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives {{[0-9]+}} : !simulation.logic<1> design hierarchy "unconnected_drive_top.child.pull0"
// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives {{[0-9]+}} : !simulation.logic<1> design hierarchy "unconnected_drive_top.child.pull1"
// CHECK-LABEL: simulation.func private @unit_0
// CHECK: simulation.logic.constant false, false
// CHECK: simulation.driver.drive
// CHECK-LABEL: simulation.func private @unit_1
// CHECK: simulation.logic.constant true, false
// CHECK: simulation.driver.drive
// CHECK-NOT: talos.sv.
