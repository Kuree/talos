// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 5.9: a string literal can be assigned to an unpacked array of
// bytes, and if the size differs it is left justified.  "five" therefore fills
// `byte unpack1[0:4]` from its first element on, leaving the one element the
// literal does not reach at zero -- a layout the literal's packed
// representation cannot express, so the bytes are placed directly.

module {
  talos.sv.symbol.definition @s0.t <{
    definition_kind = 0 : i32, hierarchical_name = "t", name = "t",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.t <{
      hierarchical_name = "t", is_uninstantiated = false, name = "t",
      node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t
    }> {
      talos.sv.symbol.instance_body @s4.t <{
        hierarchical_name = "t", name = "t", node_id = 4 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.variable @s5.unpack1 <{
          hierarchical_name = "t.unpack1", lifetime = 1 : i32,
          name = "unpack1", node_id = 5 : i64,
          semantic_type = !talos.ranged_unpacked_array<0 : 4 x !talos.integral<8, true, false, 7 : 0, byte>>
        }> {
        }
        talos.sv.symbol.procedural_block @s6 <{
          hierarchical_name = "t", node_id = 6 : i64, procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 7 : i64
          }> {
            talos.sv.expression.assignment <{
              assignment_kind = 0 : i32, node_id = 8 : i64,
              semantic_type = !talos.ranged_unpacked_array<0 : 4 x !talos.integral<8, true, false, 7 : 0, byte>>
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.named_value <{
                node_id = 9 : i64,
                referenced_path = "t.unpack1",
                referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.unpack1,
                semantic_type = !talos.ranged_unpacked_array<0 : 4 x !talos.integral<8, true, false, 7 : 0, byte>>
              }> attributes {
                is_signed = false
              } {
              }
              talos.sv.expression.conversion <{
                node_id = 10 : i64,
                semantic_type = !talos.ranged_unpacked_array<0 : 4 x !talos.integral<8, true, false, 7 : 0, byte>>
              }> attributes {
                is_signed = false
              } {
                talos.sv.expression.string_literal <{
                  constant_value = "five",
                  node_id = 11 : i64,
                  semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                }> attributes {
                  is_signed = false
                } {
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
// CHECK-DAG: %[[F:.*]] = arith.constant 102 : i8
// CHECK-DAG: %[[I:.*]] = arith.constant 105 : i8
// CHECK-DAG: %[[V:.*]] = arith.constant 118 : i8
// CHECK-DAG: %[[E:.*]] = arith.constant 101 : i8
// CHECK-DAG: %[[PAD:.*]] = arith.constant 0 : i8
// CHECK: %[[ARRAY:.*]] = simulation.aggregate.construct %[[F]], %[[I]], %[[V]], %[[E]], %[[PAD]]
// CHECK-SAME: -> !simulation.unpacked_array<0 : 4 x i8>
// CHECK: simulation.ref.store %[[ARRAY]] to %arg1
