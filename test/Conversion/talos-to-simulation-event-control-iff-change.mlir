// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 9.4.2 spells an event expression as an optional edge
// identifier, an expression, and an optional `iff` qualifier, so a level
// change qualified by `iff` is as legal as an edge qualified by one: A.6.5's
// event_expression makes the edge_identifier optional independently of the
// iff. The waiting process resumes on a change of the primary signal whose
// condition is true at that moment.

module {
  talos.sv.symbol.definition @s0.event_control_iff <{definition_kind = 0 : i32, hierarchical_name = "event_control_iff", name = "event_control_iff", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.event_control_iff <{hierarchical_name = "event_control_iff", is_uninstantiated = false, name = "event_control_iff", node_id = 3 : i64, referenced_path = "event_control_iff", referenced_symbol = @s0.event_control_iff}> {
      talos.sv.symbol.instance_body @s4.event_control_iff <{hierarchical_name = "event_control_iff", name = "event_control_iff", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.d <{hierarchical_name = "event_control_iff.d", lifetime = 1 : i32, name = "d", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s6.enable <{hierarchical_name = "event_control_iff.enable", lifetime = 1 : i32, name = "enable", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.captured <{hierarchical_name = "event_control_iff.captured", lifetime = 1 : i32, name = "captured", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "event_control_iff", node_id = 8 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 9 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = true, node_id = 10 : i64}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "event_control_iff.d", referenced_symbol = @s1.$root::@s3.event_control_iff::@s4.event_control_iff::@s5.d, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "event_control_iff.enable", referenced_symbol = @s1.$root::@s3.event_control_iff::@s4.event_control_iff::@s6.enable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "event_control_iff.captured", referenced_symbol = @s1.$root::@s3.event_control_iff::@s4.event_control_iff::@s7.captured, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "event_control_iff.d", referenced_symbol = @s1.$root::@s3.event_control_iff::@s4.event_control_iff::@s5.d, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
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
// CHECK: simulation.suspend.edge_iff change %{{.*}} iff %{{.*}} to
