// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

//   event a[2], e; int idx;
//   initial e = a[idx];
//
// IEEE 1800-2023 Table 7-1: an event array element that does not exist reads
// as null, not as the event that all zero bits name.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[NULL:.*]] = simulation.event.null
// CHECK: %[[INDEX:.*]] = arith.extsi
// CHECK: %[[ELEMENT:.*]] = simulation.ref.array_element %arg1[%[[INDEX]]]
// CHECK: %[[LOADED:.*]] = simulation.ref.load %[[ELEMENT]]
// CHECK: %[[EXISTS:.*]] = arith.andi
// CHECK: %[[READ:.*]] = arith.select %[[EXISTS]], %[[LOADED]], %[[NULL]] : !simulation.event
// CHECK: simulation.ref.store %[[READ]] to %arg2

!int = !talos.integral<32, true, false, 31 : 0, int>
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> {
        }
        talos.sv.symbol.variable @s6.e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 6 : i64, semantic_type = !talos.event}> {
        }
        talos.sv.symbol.variable @s7.idx <{hierarchical_name = "top.idx", lifetime = 1 : i32, name = "idx", node_id = 7 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.event}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.e, semantic_type = !talos.event}> attributes {is_signed = false} {
              }
              talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !talos.event}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.idx", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.idx, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
      }
    }
  }
}
