// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=WAIT

// The two arms and the selector are sources even when the target is
// itself one of the arms (4.9.2, 10.6). The record contains both state
// domains, a short packed value and a value spanning three words.
// CHECK: assign {top.a, top.b, top.sel}
// CHECK-NEXT: force {top.a, top.b, top.sel}
// WAIT-COUNT-2: simulation.suspend.any {{.*}} edges [0, 0, 0]

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!small = !talos.ranged_packed_array<7 : 0 x !bit>
!wide = !talos.ranged_packed_array<129 : 0 x !logic>
!pair = !talos.source_aggregate<"top", true, false, false, false, false, false, 72, 72, 72, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, type = !talos.ranged_packed_array<63 : 0 x !bit>},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !small}]>
!packed = !talos.source_aggregate<"top", true, true, false, false, false, false, 130, 130, 130, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !wide},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<129 : 0 x !bit>}]>
!overlay = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 72, 72, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !pair},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !small}]>
!record = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 332, 332, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !overlay},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_unpacked_array<0 : 1 x !packed>}]>

module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !record}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 5 : i64, semantic_type = !record}> {}
        talos.sv.symbol.variable @sel <{hierarchical_name = "top.sel", lifetime = 1 : i32, name = "sel", node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 8 : i64}> {
            talos.sv.statement.procedural_assign <{is_force = false, node_id = 9 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !record}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !record}> {}
                talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 12 : i64, semantic_type = !record}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.sel", referenced_symbol = @root::@top::@body::@sel, semantic_type = !bit}> {}
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !record}> {}
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !record}> {}
                }
              }
            }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 16 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !record}> {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !record}> {}
                talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 19 : i64, semantic_type = !record}> {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.sel", referenced_symbol = @root::@top::@body::@sel, semantic_type = !bit}> {}
                  talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !record}> {}
                  talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !record}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
