// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 11.5.1: v[1][i -: 4096] = 1 stores the whole selection where
// it lies in the element v[1]. Where it reaches over one end, one store
// replaces its bits inside in the first or last 4096 bits of the element. The
// code is the same for every width: one store for each possible overlap made
// it, and the time to compile it, grow with the width.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[ELEMENT:.*]] = simulation.ref.subelement %{{.*}}{{\[\[}}1]]
// CHECK: %[[LOW:.*]] = arith.subi
// CHECK: %[[GE:.*]] = arith.cmpi sge, %[[LOW]], %{{c0_.*}} :
// CHECK: %[[LE:.*]] = arith.cmpi sle, %[[LOW]], %{{c4096_.*}} :
// CHECK: %[[INSIDE:.*]] = arith.andi %[[GE]], %[[LE]]
// CHECK-NEXT: cf.cond_br %[[INSIDE]], ^[[WHOLE:.*]], ^[[OUTSIDE:.*]]
// CHECK-NEXT: ^[[RESUME:.*]]: // {{.*}}
// CHECK-NEXT: simulation.return
// CHECK: ^[[WHOLE]]:
// CHECK-NEXT: %[[PART:.*]] = simulation.ref.dyn_extract %[[ELEMENT]] from %[[LOW]]
// CHECK-NOT: cf.
// CHECK: simulation.ref.store %{{.*}} to %[[PART]]
// CHECK-NEXT: cf.br ^[[RESUME]]{{$}}
// CHECK-NEXT: ^[[OUTSIDE]]:
// CHECK: %[[ABOVE:.*]] = arith.cmpi sgt, %[[LOW]], %{{c-4096_.*}} :
// CHECK: %[[BELOW:.*]] = arith.cmpi slt, %[[LOW]], %{{c8192_.*}} :
// CHECK: %[[OVERLAPS:.*]] = arith.andi %[[ABOVE]], %[[BELOW]]
// CHECK-NEXT: cf.cond_br %[[OVERLAPS]], ^[[BOUNDARY:.*]], ^[[RESUME]]{{$}}
// CHECK-NEXT: ^[[BOUNDARY]]:
// CHECK: %[[NEGATIVE:.*]] = arith.cmpi slt, %[[LOW]], %{{c0_.*}} :
// CHECK: %[[START:.*]] = arith.select %[[NEGATIVE]], %{{c0_.*}}, %{{c4096_.*}} :
// CHECK-NEXT: %[[WINDOW:.*]] = simulation.ref.dyn_extract %[[ELEMENT]] from %[[START]]
// CHECK-NEXT: %[[OFFSET:.*]] = arith.subi %[[LOW]], %[[START]]
// CHECK-NEXT: %[[OLD:.*]] = simulation.ref.load %[[WINDOW]]
// CHECK: %[[NEW:.*]] = simulation.bits.dyn_insert %{{.*}} into %[[OLD]] at %[[OFFSET]]
// CHECK-NEXT: simulation.ref.store %[[NEW]] to %[[WINDOW]]
// CHECK-NEXT: cf.br ^[[RESUME]]{{$}}
// CHECK-NEXT: }

!t0 = !talos.integral<32, true, false, 31 : 0, int>
!t1 = !talos.ranged_packed_array<8191 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!t2 = !talos.ranged_packed_array<8191 : 4096 x !talos.integral<1, false, false, 0 : 0, bit>>
!t3 = !talos.ranged_packed_array<4095 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>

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
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !t2}> {
              talos.sv.expression.range_select <{node_id = 11 : i64, selection_kind = 2 : i32, semantic_type = !t2}> {
                talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !t1}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.v, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !t1>}> {}
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 14 : i64, semantic_type = !t0}> {}
                }
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.i, semantic_type = !t0}> {}
                talos.sv.expression.integer_literal <{constant_value = "4096", node_id = 16 : i64, semantic_type = !t0}> {}
              }
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "4096'h1", node_id = 19 : i64, semantic_type = !t3}> {}
            }
          }
        }
      }
    }
  }
}
