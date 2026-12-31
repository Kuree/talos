// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// @(~t.s.p[1].q[8]) reads bit 81 even when another member of the
// unpacked union changes a different part of the shared bits (9.4.2).
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!i = !talos.integral<32, true, false, 31 : 0, int>
!word = !talos.ranged_packed_array<72 : 0 x !logic>
!p = !talos.source_aggregate<"top", true, true, false, false, true, false, 73, 73, 73, 0, [
  {name = "q", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !word}]>
!pa = !talos.ranged_packed_array<1 : 0 x !p>
!s = !talos.source_aggregate<"top", true, false, false, false, true, false, 282, 282, 282, 0, [
  {name = "k", ordinal = 0 : i32, packed_offset = 146 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<135 : 0 x !bit>},
  {name = "p", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !pa}]>
!t = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 282, 282, 0, [
  {name = "s", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !s},
  {name = "all", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<281 : 0 x !bit>}]>
module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.field @s <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.s", name = "s", node_id = 4 : i64, semantic_type = !s}> {}
        talos.sv.symbol.field @p <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.p", name = "p", node_id = 5 : i64, semantic_type = !pa}> {}
        talos.sv.symbol.field @q <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.q", name = "q", node_id = 6 : i64, semantic_type = !word}> {}
        talos.sv.symbol.variable @t <{hierarchical_name = "top.t", lifetime = 1 : i32, name = "t", node_id = 7 : i64, semantic_type = !t}> {}
        talos.sv.symbol.procedural_block @proc <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.timed <{node_id = 9 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 10 : i64}> {
              talos.sv.expression.unary_op <{node_id = 11 : i64, operator_kind = 2 : i32, semantic_type = !logic}> {
                talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !logic}> {
                  talos.sv.expression.member_access <{node_id = 13 : i64, referenced_path = "top.q", referenced_symbol = @root::@i::@body::@q, semantic_type = !word}> attributes {field_ordinal = 0 : i64, member_name = "q", packed_offset = 0 : i64} {
                    talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !p}> {
                      talos.sv.expression.member_access <{node_id = 15 : i64, referenced_path = "top.p", referenced_symbol = @root::@i::@body::@p, semantic_type = !pa}> attributes {field_ordinal = 1 : i64, member_name = "p", packed_offset = 0 : i64} {
                        talos.sv.expression.member_access <{node_id = 16 : i64, referenced_path = "top.s", referenced_symbol = @root::@i::@body::@s, semantic_type = !s}> attributes {field_ordinal = 0 : i64, member_name = "s", packed_offset = 0 : i64} {
                          talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.t", referenced_symbol = @root::@i::@body::@t, semantic_type = !t}> {}
                        }
                      }
                      talos.sv.expression.integer_literal <{node_id = 18 : i64, constant_value = "1", semantic_type = !i}> {}
                    }
                  }
                  talos.sv.expression.integer_literal <{node_id = 19 : i64, constant_value = "8", semantic_type = !i}> {}
                }
              }
            }
            talos.sv.statement.empty <{node_id = 20 : i64}> {}
          }
        }
      }
    }
  }
}

// CHECK: simulation.ref.extract %{{.*}} from 81
// CHECK: simulation.observer.bind
// CHECK-SAME: !simulation.ref<!simulation.unpacked_union
// CHECK-SAME: !simulation.ref<!simulation.logic<1>>
// CHECK: simulation.suspend.observe
