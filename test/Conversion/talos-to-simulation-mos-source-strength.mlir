// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Hand-authored semantic IR checks the source-net specialization boundary:
// an undelayed MOS primitive becomes a directed controlled topology edge and
// publishes only its normalized control. The ordinary output driver is gone.
module {
  talos.sv.symbol.definition @s0.mos_topology <{definition_kind = 0 : i32, hierarchical_name = "mos_topology", name = "mos_topology", node_id = 0 : i64}> {
    talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
      talos.sv.symbol.instance @s2.mos_topology <{hierarchical_name = "mos_topology", is_uninstantiated = false, name = "mos_topology", node_id = 2 : i64, referenced_path = "mos_topology", referenced_symbol = @s0.mos_topology}> {
        talos.sv.symbol.instance_body @s3.mos_topology <{hierarchical_name = "mos_topology", name = "mos_topology", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.net @s4.source <{hierarchical_name = "mos_topology.source", is_implicit = false, name = "source", net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.symbol.net @s5.out <{hierarchical_name = "mos_topology.out", is_implicit = false, name = "out", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.symbol.variable @s6.control <{hierarchical_name = "mos_topology.control", lifetime = 1 : i32, name = "control", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.symbol.primitive_instance @s7.m <{hierarchical_name = "mos_topology.m", name = "m", node_id = 7 : i64}> attributes {primitive_name = "nmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "mos_topology.out", referenced_symbol = @s1.$root::@s2.mos_topology::@s3.mos_topology::@s5.out, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
              talos.sv.expression.empty_argument <{node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "mos_topology.source", referenced_symbol = @s1.$root::@s2.mos_topology::@s3.mos_topology::@s4.source, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "mos_topology.control", referenced_symbol = @s1.$root::@s2.mos_topology::@s3.mos_topology::@s6.control, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.net.pass.decl {{[0-9]+}} in {{[0-9]+}} {{[0-9]+}}[0] to {{[0-9]+}}[0] width 1 reversed = false
// CHECK-SAME: controlled = true
// CHECK-SAME: directed = true
// CHECK: simulation.net.pass.control {{[0-9]+}} =
// CHECK-NOT: simulation.driver.decl
