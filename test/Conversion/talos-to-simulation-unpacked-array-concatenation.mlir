// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 10.10: an unpacked array concatenation composes the target
// from items that are each either one element or an unpacked array of them,
// arranged left to right. Both targets here are fixed-size, so every item's
// element count is known and the result is built directly.

module {
  talos.sv.symbol.definition @s0.unpacked_concatenation <{definition_kind = 0 : i32, hierarchical_name = "unpacked_concatenation", name = "unpacked_concatenation", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.unpacked_concatenation <{hierarchical_name = "unpacked_concatenation", is_uninstantiated = false, name = "unpacked_concatenation", node_id = 3 : i64, referenced_path = "unpacked_concatenation", referenced_symbol = @s0.unpacked_concatenation}> {
      talos.sv.symbol.instance_body @s4.unpacked_concatenation <{hierarchical_name = "unpacked_concatenation", name = "unpacked_concatenation", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.type_alias @s5.ai3_t <{hierarchical_name = "unpacked_concatenation.ai3_t", name = "ai3_t", node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 3 x !talos.integral<32, true, false, 31 : 0, int>>}> {
        }
        talos.sv.symbol.variable @s6.a3 <{hierarchical_name = "unpacked_concatenation.a3", lifetime = 1 : i32, name = "a3", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 3 x !talos.integral<32, true, false, 31 : 0, int>>}> {
        }
        talos.sv.symbol.variable @s7.a9 <{hierarchical_name = "unpacked_concatenation.a9", lifetime = 1 : i32, name = "a9", node_id = 7 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 9 x !talos.integral<32, true, false, 31 : 0, int>>}> {
        }
        talos.sv.symbol.variable @s8.s0 <{hierarchical_name = "unpacked_concatenation.s0", lifetime = 1 : i32, name = "s0", node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s9.descending <{hierarchical_name = "unpacked_concatenation.descending", lifetime = 1 : i32, name = "descending", node_id = 9 : i64, semantic_type = !talos.ranged_unpacked_array<3 : 1 x !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {
        }
        talos.sv.symbol.variable @s10.s4 <{hierarchical_name = "unpacked_concatenation.s4", lifetime = 1 : i32, name = "s4", node_id = 10 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 4 x !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "unpacked_concatenation", node_id = 11 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 12 : i64}> {
            talos.sv.statement.list <{node_id = 13 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 9 x !talos.integral<32, true, false, 31 : 0, int>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "unpacked_concatenation.a9", referenced_symbol = @s1.$root::@s3.unpacked_concatenation::@s4.unpacked_concatenation::@s7.a9, semantic_type = !talos.ranged_unpacked_array<1 : 9 x !talos.integral<32, true, false, 31 : 0, int>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.concatenation <{node_id = 17 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 9 x !talos.integral<32, true, false, 31 : 0, int>>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "unpacked_concatenation.a3", referenced_symbol = @s1.$root::@s3.unpacked_concatenation::@s4.unpacked_concatenation::@s6.a3, semantic_type = !talos.ranged_unpacked_array<1 : 3 x !talos.integral<32, true, false, 31 : 0, int>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "unpacked_concatenation.a3", referenced_symbol = @s1.$root::@s3.unpacked_concatenation::@s4.unpacked_concatenation::@s6.a3, semantic_type = !talos.ranged_unpacked_array<1 : 3 x !talos.integral<32, true, false, 31 : 0, int>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "6", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 4 x !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "unpacked_concatenation.s4", referenced_symbol = @s1.$root::@s3.unpacked_concatenation::@s4.unpacked_concatenation::@s10.s4, semantic_type = !talos.ranged_unpacked_array<1 : 4 x !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.concatenation <{node_id = 26 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 4 x !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "unpacked_concatenation.s0", referenced_symbol = @s1.$root::@s3.unpacked_concatenation::@s4.unpacked_concatenation::@s8.s0, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "unpacked_concatenation.descending", referenced_symbol = @s1.$root::@s3.unpacked_concatenation::@s4.unpacked_concatenation::@s9.descending, semantic_type = !talos.ranged_unpacked_array<3 : 1 x !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {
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

// `{a3, 4, 5, a3, 6}` spreads the three elements of `a3` twice among the four
// single-element items, filling the nine-element target in item order.
// CHECK-LABEL: simulation.func private @unit_0
// CHECK-DAG: %[[C4:.*]] = arith.constant 4 : i32
// CHECK-DAG: %[[C5:.*]] = arith.constant 5 : i32
// CHECK-DAG: %[[C6:.*]] = arith.constant 6 : i32
// CHECK: %[[A0:.*]] = simulation.ref.load
// CHECK: %[[A1:.*]] = simulation.ref.load
// CHECK: %[[A2:.*]] = simulation.ref.load
// CHECK: simulation.aggregate.construct %[[A0]], %[[A1]], %[[A2]], %[[C4]], %[[C5]], %[[A0]], %[[A1]], %[[A2]], %[[C6]] :
// CHECK-SAME: -> !simulation.unpacked_array<1 : 9 x i32>

// A descending item keeps its own left-to-right order, which is the order the
// aggregate already indexes, so no reversal is introduced.
// CHECK: %[[S0:.*]] = simulation.ref.load %arg3
// CHECK: simulation.ref.subelement %arg4{{\[\[}}0]]
// CHECK: %[[D0:.*]] = simulation.ref.load
// CHECK: simulation.ref.subelement %arg4{{\[\[}}1]]
// CHECK: %[[D1:.*]] = simulation.ref.load
// CHECK: simulation.ref.subelement %arg4{{\[\[}}2]]
// CHECK: %[[D2:.*]] = simulation.ref.load
// CHECK: simulation.aggregate.construct %[[S0]], %[[D0]], %[[D1]], %[[D2]] :
