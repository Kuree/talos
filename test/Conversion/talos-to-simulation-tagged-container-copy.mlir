// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A whole record assignment copies the active alternative through a fixed
// array. Each slot can hold a different kind of container (7.3.2, 7.6).
!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!q = !talos.queue<!int, 0>
!d = !talos.dynarray<!talos.ranged_packed_array<136 : 0 x !logic>>
!a = !talos.assoc<!int, !talos.ranged_packed_array<78 : 0 x !bit>, false>
!u = !talos.source_aggregate<"top", false, true, true, false, false, false, 0, 32, 32, 0, [
  {name = "Q", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !q},
  {name = "D", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !d},
  {name = "A", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !a},
  {name = "N", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>
!s = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 32, 32, 0, [
  {name = "v", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 0 x !u>}]>

module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 4 : i64, semantic_type = !s}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 5 : i64, semantic_type = !s}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !s}> {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.y", referenced_symbol = @root::@i::@body::@y, semantic_type = !s}> {}
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.x", referenced_symbol = @root::@i::@body::@x, semantic_type = !s}> {}
            }
          }
        }
        talos.sv.symbol.variable @z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 11 : i64, semantic_type = !s}> {}
        // A reader of y makes content comparisons observable (9.4.2).
        talos.sv.symbol.procedural_block @reader <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !s}> {
              talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.z", referenced_symbol = @root::@i::@body::@z, semantic_type = !s}> {}
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.y", referenced_symbol = @root::@i::@body::@y, semantic_type = !s}> {}
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.union.is_active {{.*}}[0]
// CHECK: simulation.container.clone %{{[^, ]+}}, %{{.+}}
// CHECK: simulation.union.construct
// CHECK: arith.select
// CHECK: simulation.union.is_active {{.*}}[1]
// CHECK: simulation.container.clone %{{[^, ]+}}, %{{.+}}
// CHECK: simulation.union.is_active {{.*}}[2]
// CHECK: simulation.container.clone %{{[^, ]+}}, %{{.+}}
// CHECK: simulation.ref.store
