// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.dynamic_slice_lvalue <{definition_kind = 0 : i32, hierarchical_name = "dynamic_slice_lvalue", name = "dynamic_slice_lvalue", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.dynamic_slice_lvalue <{hierarchical_name = "dynamic_slice_lvalue", is_uninstantiated = false, name = "dynamic_slice_lvalue", node_id = 3 : i64, referenced_path = "dynamic_slice_lvalue", referenced_symbol = @s0.dynamic_slice_lvalue}> {
      talos.sv.symbol.instance_body @s4.dynamic_slice_lvalue <{hierarchical_name = "dynamic_slice_lvalue", name = "dynamic_slice_lvalue", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.value <{hierarchical_name = "dynamic_slice_lvalue.value", lifetime = 1 : i32, name = "value", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<11 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s6.index <{hierarchical_name = "dynamic_slice_lvalue.index", lifetime = 1 : i32, name = "index", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<6 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s7.replacement <{hierarchical_name = "dynamic_slice_lvalue.replacement", lifetime = 1 : i32, name = "replacement", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "dynamic_slice_lvalue", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<11 : 8 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.range_select <{node_id = 11 : i64, selection_kind = 2 : i32, semantic_type = !talos.ranged_packed_array<11 : 8 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "dynamic_slice_lvalue.value", referenced_symbol = @s1.$root::@s3.dynamic_slice_lvalue::@s4.dynamic_slice_lvalue::@s5.value, semantic_type = !talos.ranged_packed_array<11 : 4 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "dynamic_slice_lvalue.index", referenced_symbol = @s1.$root::@s3.dynamic_slice_lvalue::@s4.dynamic_slice_lvalue::@s6.index, semantic_type = !talos.ranged_packed_array<6 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "4", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "dynamic_slice_lvalue.replacement", referenced_symbol = @s1.$root::@s3.dynamic_slice_lvalue::@s4.dynamic_slice_lvalue::@s7.replacement, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: %[[LOW:.*]] = simulation.logic.to_bits
// CHECK: simulation.logic.compare case_eq
// CHECK: arith.cmpi sge, %[[LOW]],
// CHECK: arith.cmpi sle, %[[LOW]],
// CHECK: %[[WHOLE:.*]] = simulation.ref.dyn_extract %[[VALUE:.*]] from %[[LOW]]
// CHECK-NEXT: simulation.ref.store %{{.*}} to %[[WHOLE]]

// IEEE 1800-2023 11.5.1: only the bits in range are written. A slice hanging
// off either end replaces a part of the first or last four bits. Its offset
// from them is negative at the low end, where it loses the replacement's low
// bits, and positive at the high end, where it keeps them.
// CHECK: %[[BELOW:.*]] = arith.cmpi slt, %[[LOW]], %{{c0_.*}} :
// CHECK: %[[START:.*]] = arith.select %[[BELOW]], %{{c0_.*}}, %{{c4_.*}} :
// CHECK-NEXT: %[[WINDOW:.*]] = simulation.ref.dyn_extract %[[VALUE]] from %[[START]]
// CHECK-NEXT: %[[OFFSET:.*]] = arith.subi %[[LOW]], %[[START]]
// CHECK-NEXT: %[[OLD:.*]] = simulation.ref.load %[[WINDOW]]
// CHECK-NEXT: %[[NEW:.*]] = simulation.logic.dyn_insert %{{.*}} into %[[OLD]] at %[[OFFSET]]
// CHECK-NEXT: simulation.ref.store %[[NEW]] to %[[WINDOW]]
// CHECK-NOT: talos.sv.
