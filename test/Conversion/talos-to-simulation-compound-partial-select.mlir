// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 11.4.1, 11.5.1: v[1][i -: 2] ^= '1 reads the selection from
// the value of the element v[1], where bits outside of it read as zero, and
// not through a reference that reaches into v[0] or v[2].
// Where it lies in the element, only its own bits are read.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[ELEMENT:.*]] = simulation.ref.subelement %{{.*}}{{\[\[}}1]]
// CHECK: %[[LOW:.*]] = arith.subi
// CHECK-NOT: simulation.ref.dyn_extract
// CHECK: arith.cmpi sge, %[[LOW]], %{{c0_.*}} :
// CHECK: arith.cmpi sle, %[[LOW]], %{{c6_.*}} :
// CHECK: %[[INSIDE:.*]] = arith.andi
// CHECK-NEXT: cf.cond_br %[[INSIDE]], ^[[WHOLE:.*]], ^[[BOUNDARY:bb[0-9]+]]
// CHECK: ^[[BOUNDARY]]:
// CHECK: %[[START:.*]] = arith.select %{{.*}}, %{{c0_.*}}, %{{c6_.*}} :
// CHECK-NEXT: %[[WINDOW:.*]] = simulation.ref.dyn_extract %[[ELEMENT]] from %[[START]]
// CHECK-NEXT: %[[OFFSET:.*]] = arith.subi %[[LOW]], %[[START]]
// CHECK-NEXT: %[[BITS:.*]] = simulation.ref.load %[[WINDOW]]
// CHECK-NEXT: %[[CLIPPED:.*]] = simulation.bits.dyn_extract %[[BITS]] from %[[OFFSET]]
// CHECK-NEXT: %[[PADDED:.*]] = simulation.packed.unflatten %[[CLIPPED]]
// CHECK-NEXT: cf.br ^[[RESUME:.*]](%[[PADDED]] :
// CHECK: ^[[WHOLE]]:
// CHECK-NEXT: %[[PART:.*]] = simulation.ref.dyn_extract %[[ELEMENT]] from %[[LOW]]
// CHECK-NEXT: %[[VALUE:.*]] = simulation.ref.load %[[PART]]
// CHECK-NEXT: cf.br ^[[RESUME]](%[[VALUE]] :
// CHECK: ^[[RESUME]](%[[OLD:.*]]: !
// CHECK-NEXT: %[[OLD_BITS:.*]] = simulation.packed.flatten %[[OLD]]
// CHECK: arith.xori %[[OLD_BITS]],

!t0 = !talos.integral<32, true, false, 31 : 0, int>
!t1 = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!t2 = !talos.ranged_packed_array<7 : 6 x !talos.integral<1, false, false, 0 : 0, bit>>
!t3 = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.port @s5.i <{direction = 0 : i32, hierarchical_name = "top.i", name = "i", node_id = 5 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.net @s6.i <{hierarchical_name = "top.i", is_implicit = false, name = "i", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !t0}> attributes {inferred_input_net} {}
        talos.sv.symbol.variable @s7.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 7 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !t1>}> {}
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, operator_kind = 7 : i32, semantic_type = !t2}> {
              talos.sv.expression.range_select <{node_id = 11 : i64, selection_kind = 2 : i32, semantic_type = !t2}> {
                talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !t1}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.v, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !t1>}> {}
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 14 : i64, semantic_type = !t0}> {}
                }
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.i, semantic_type = !t0}> {}
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 16 : i64, semantic_type = !t0}> {}
              }
              talos.sv.expression.binary_op <{node_id = 17 : i64, operator_kind = 7 : i32, semantic_type = !t3}> {
                talos.sv.expression.l_value_reference <{node_id = 18 : i64, semantic_type = !t2}> {}
                talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "2'b11", node_id = 19 : i64, semantic_type = !t3}> {}
              }
            }
          }
        }
      }
    }
  }
}
