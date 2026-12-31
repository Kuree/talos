// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// $fmonitor compares the arguments after its descriptor. Packed aggregates,
// arrays and integral records have fixed images. A union keeps its type.
// CHECK: simulation.monitor.current
// CHECK: simulation.monitor.changed {{.*}} : i33, !simulation.logic<65>, i129, !simulation.logic<144>, i32, !simulation.logic<72>
// CHECK: simulation.display
// CHECK: simulation.suspend.observe
// CHECK-SAME: !simulation.unpacked_union
// CHECK: simulation.monitor.register {{.*}} file

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!word = !talos.ranged_packed_array<15 : 0 x !bit>
!small = !talos.ranged_packed_array<32 : 0 x !bit>
!middle = !talos.ranged_packed_array<64 : 0 x !logic>
!large = !talos.ranged_packed_array<128 : 0 x !bit>
!wide = !talos.ranged_packed_array<71 : 0 x !logic>
!pa = !talos.ranged_packed_array<1 : 0 x !wide>
!ps = !talos.source_aggregate<"top", true, false, false, false, true, false, 65, 65, 65, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !middle}]>
!pu = !talos.source_aggregate<"top", true, true, false, false, false, false, 129, 129, 129, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !large},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !large}]>
!ua = !talos.ranged_unpacked_array<0 : 1 x !word>
!us = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !wide}]>
!uu = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 33, 33, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !small},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !word}]>

module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !small}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 5 : i64, semantic_type = !ps}> {}
        talos.sv.symbol.variable @c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 6 : i64, semantic_type = !pu}> {}
        talos.sv.symbol.variable @d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 7 : i64, semantic_type = !pa}> {}
        talos.sv.symbol.variable @e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 8 : i64, semantic_type = !ua}> {}
        talos.sv.symbol.variable @f <{hierarchical_name = "top.f", lifetime = 1 : i32, name = "f", node_id = 9 : i64, semantic_type = !us}> {}
        talos.sv.symbol.variable @g <{hierarchical_name = "top.g", lifetime = 1 : i32, name = "g", node_id = 10 : i64, semantic_type = !uu}> {}
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
            talos.sv.expression.call <{argument_count = 8 : i64, callee_name = "$fmonitor", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 13 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @root::@top::@body}> {
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
              talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !small}> {}
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !ps}> {}
              talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.c", referenced_symbol = @root::@top::@body::@c, semantic_type = !pu}> {}
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.d", referenced_symbol = @root::@top::@body::@d, semantic_type = !pa}> {}
              talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !ua}> {}
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.f", referenced_symbol = @root::@top::@body::@f, semantic_type = !us}> {}
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.g", referenced_symbol = @root::@top::@body::@g, semantic_type = !uu}> {}
            }
          }
        }
      }
    }
  }
}
