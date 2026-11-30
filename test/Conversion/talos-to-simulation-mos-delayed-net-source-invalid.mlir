// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A delayed resolved-net source becomes one strength-carrying directed edge;
// it must not fall back to a fixed-strength ordinary primitive driver.
module {
  talos.sv.symbol.definition @s0.delayed_mos <{definition_kind = 0 : i32, hierarchical_name = "delayed_mos", name = "delayed_mos", node_id = 0 : i64}> {
    talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
      talos.sv.symbol.instance @s2.delayed_mos <{hierarchical_name = "delayed_mos", is_uninstantiated = false, name = "delayed_mos", node_id = 2 : i64, referenced_path = "delayed_mos", referenced_symbol = @s0.delayed_mos}> {
        talos.sv.symbol.instance_body @s3.delayed_mos <{hierarchical_name = "delayed_mos", name = "delayed_mos", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.net @s4.source <{hierarchical_name = "delayed_mos.source", is_implicit = false, name = "source", net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.symbol.net @s5.out <{hierarchical_name = "delayed_mos.out", is_implicit = false, name = "out", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.symbol.variable @s6.control <{hierarchical_name = "delayed_mos.control", lifetime = 1 : i32, name = "control", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.symbol.primitive_instance @s7.m <{delay_fs = array<i64: 1000000>, hierarchical_name = "delayed_mos.m", name = "m", node_id = 7 : i64}> attributes {primitive_name = "nmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "delayed_mos.out", referenced_symbol = @s1.$root::@s2.delayed_mos::@s3.delayed_mos::@s5.out, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
              talos.sv.expression.empty_argument <{node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "delayed_mos.source", referenced_symbol = @s1.$root::@s2.delayed_mos::@s3.delayed_mos::@s4.source, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "delayed_mos.control", referenced_symbol = @s1.$root::@s2.delayed_mos::@s3.delayed_mos::@s6.control, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.net.pass.decl 0
// CHECK-SAME: controlled = true
// CHECK-SAME: delayed = true
// CHECK-SAME: directed = true
// CHECK: simulation.net.mos.drive_delayed 0 =
// CHECK-SAME: after[
