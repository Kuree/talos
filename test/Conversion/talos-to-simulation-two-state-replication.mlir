// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 11.4.12.1: packed replication repeats the self-determined
// operand a constant number of times. This hand-authored semantic input guards
// the compact two-state lowering independently of the source frontend.
module {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @s2.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 2 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s3.m <{hierarchical_name = "m", name = "m", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s4.input_bit <{hierarchical_name = "m.input_bit", lifetime = 1 : i32, name = "input_bit", node_id = 4 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s5.result <{hierarchical_name = "m.result", lifetime = 1 : i32, name = "result", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "m", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "m.result", referenced_symbol = @s1.$root::@s2.m::@s3.m::@s5.result, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.replication <{node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                talos.sv.expression.integer_literal <{constant_value = "8", is_declared_unsized = true, node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.concatenation <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "m.input_bit", referenced_symbol = @s1.$root::@s2.m::@s3.m::@s4.input_bit, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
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

// CHECK: %[[BIT:.*]] = simulation.ref.load
// CHECK: %[[LOGIC:.*]] = simulation.logic.from_bits %[[BIT]]
// CHECK: %[[REPEATED:.*]] = simulation.logic.replicate %[[LOGIC]] times 8
// CHECK: %[[BITS:.*]] = simulation.logic.to_bits %[[REPEATED]]
// CHECK: %[[PACKED:.*]] = simulation.packed.unflatten %[[BITS]]
// CHECK: simulation.ref.store %[[PACKED]]
