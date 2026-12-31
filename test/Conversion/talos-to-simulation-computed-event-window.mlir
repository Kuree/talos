// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The evaluator takes the whole array. Only a[1].r can change the value
// of $realtobits(a[1].r) (9.4.2).
!i = !talos.integral<32, true, false, 31 : 0, int>
!bits = !talos.integral<64, false, false, 63 : 0, longint>
!s = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 96, 96, 0, [
  {name = "n", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !i},
  {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>
!array = !talos.ranged_unpacked_array<0 : 1 x !s>
module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.field @r <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.r", name = "r", node_id = 14 : i64, semantic_type = !talos.real}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !array}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 5 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.timed <{node_id = 6 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 7 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$realtobits", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 8 : i64, semantic_type = !bits, subroutine_kind = 0 : i32}> {
                talos.sv.expression.member_access <{node_id = 9 : i64, referenced_path = "top.r", referenced_symbol = @root::@i::@body::@r, semantic_type = !talos.real}> attributes {field_ordinal = 1 : i64, member_name = "r", packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 10 : i64, semantic_type = !s}> {
                    talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.a", referenced_symbol = @root::@i::@body::@a, semantic_type = !array}> {}
                    talos.sv.expression.integer_literal <{node_id = 12 : i64, constant_value = "1", semantic_type = !i}> {}
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 13 : i64}> {}
          }
        }
        talos.sv.symbol.procedural_block @waiting <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.wait <{node_id = 16 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$realtobits", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 17 : i64, semantic_type = !bits, subroutine_kind = 0 : i32}> {
              talos.sv.expression.member_access <{node_id = 18 : i64, referenced_path = "top.r", referenced_symbol = @root::@i::@body::@r, semantic_type = !talos.real}> attributes {field_ordinal = 1 : i64, member_name = "r", packed_offset = 0 : i64} {
                talos.sv.expression.element_select <{node_id = 19 : i64, semantic_type = !s}> {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.a", referenced_symbol = @root::@i::@body::@a, semantic_type = !array}> {}
                  talos.sv.expression.integer_literal <{node_id = 21 : i64, constant_value = "1", semantic_type = !i}> {}
                }
              }
            }
            talos.sv.statement.empty <{node_id = 22 : i64}> {}
          }
        }
      }
    }
  }
}

// CHECK: simulation.observer.bind
// CHECK-SAME: !simulation.ref<!simulation.unpacked_array
// CHECK-SAME: !simulation.ref<f64>
// CHECK: simulation.suspend.observe
// CHECK: simulation.suspend.change {{.*}}schedule.condition_wait{{.*}} : !simulation.ref<f64>
