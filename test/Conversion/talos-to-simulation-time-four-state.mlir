// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// `time` is a four-state 64-bit unsigned integer, not a two-state one
// (IEEE 1800-2017 Table 6-8). Normalizing it to a plain i64 would give an
// uninitialized `time` variable the value zero instead of x, and would send
// its arithmetic down the two-state path where unknown bits cannot exist.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: !simulation.ref<!simulation.logic<64>>
// CHECK: %[[LHS:.*]] = simulation.ref.load
// CHECK: simulation.logic.binary add %[[LHS]], %[[LHS]] : !simulation.logic<64>

module {
  talos.sv.symbol.definition @s0.t <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.t <{hierarchical_name = "t", is_uninstantiated = false, name = "t", node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t}> {
      talos.sv.symbol.instance_body @s4.t <{hierarchical_name = "t", name = "t", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.slot <{hierarchical_name = "t.slot", lifetime = 1 : i32, name = "slot", node_id = 5 : i64, semantic_type = !talos.time}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "t", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 7 : i64}> {
            talos.sv.statement.list <{node_id = 8 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.time}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "t.slot", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.slot, semantic_type = !talos.time}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.binary_op <{node_id = 12 : i64, operator_kind = 0 : i32, semantic_type = !talos.time}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "t.slot", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.slot, semantic_type = !talos.time}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "t.slot", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.slot, semantic_type = !talos.time}> attributes {is_signed = false} {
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
}
