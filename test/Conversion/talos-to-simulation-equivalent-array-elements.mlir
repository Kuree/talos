// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Assignment uses the source representation for the bulk transfer, then
// converts equivalent packed shapes and nested bounds (6.22.2, 7.6).
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!byte = !talos.ranged_packed_array<7 : 0 x !bit>
!pair = !talos.ranged_packed_array<1 : 0 x !talos.ranged_packed_array<0 : 3 x !bit>>
!q = !talos.queue<!talos.ranged_unpacked_array<0 : 1 x !byte>, 0>
!a = !talos.ranged_unpacked_array<1 : 0 x !talos.ranged_unpacked_array<3 : 2 x !pair>>
module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @m <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 4 : i64, semantic_type = !q}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !a}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !a}> {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.a", referenced_symbol = @r::@i::@m::@a, semantic_type = !a}> {}
              talos.sv.expression.conversion <{node_id = 10 : i64, semantic_type = !a}> attributes {is_implicit = true} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.q", referenced_symbol = @r::@i::@m::@q, semantic_type = !q}> {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.container.export_fixed
// CHECK-SAME: element_span = 16 : i64
// CHECK: simulation.ref.store
// CHECK-SAME: !simulation.unpacked_array<1 : 0 x !simulation.unpacked_array<3 : 2 x !simulation.packed_array<1 : 0 x !simulation.packed_array<0 : 3 x i1
