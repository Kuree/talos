// RUN: not talos-opt %s '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s

module {
  talos.sv.symbol.definition @child <{definition_kind = 0 : i32, name = "child", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @top_i <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @top_b <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 6 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.instance @called <{hierarchical_name = "top.called", name = "called", node_id = 7 : i64, referenced_path = "child", referenced_symbol = @child}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "wake", formal_ordinal = 0 : i64, formal_path = "top.called.wake", formal_symbol = @root::@top_i::@top_b::@called::@called_b::@called_p, formal_type = !talos.event, internal_path = "top.called.wake", internal_symbol = @root::@top_i::@top_b::@called::@called_b::@called_v, is_ansi = true, is_net = false, node_id = 8 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$global_clock", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 9 : i64, semantic_type = !talos.event, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @root::@top_i::@top_b}> {}
          }
          talos.sv.symbol.instance_body @called_b <{hierarchical_name = "top.called", name = "child", node_id = 10 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
            talos.sv.symbol.port @called_p <{direction = 0 : i32, hierarchical_name = "top.called.wake", name = "wake", node_id = 11 : i64, semantic_type = !talos.event}> {}
            talos.sv.symbol.variable @called_v <{hierarchical_name = "top.called.wake", lifetime = 1 : i32, name = "wake", node_id = 12 : i64, semantic_type = !talos.event}> {}
          }
        }
        talos.sv.symbol.instance @effect <{hierarchical_name = "top.effect", name = "effect", node_id = 13 : i64, referenced_path = "child", referenced_symbol = @child}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "wake", formal_ordinal = 0 : i64, formal_path = "top.effect.wake", formal_symbol = @root::@top_i::@top_b::@effect::@effect_b::@effect_p, formal_type = !talos.event, internal_path = "top.effect.wake", internal_symbol = @root::@top_i::@top_b::@effect::@effect_b::@effect_v, is_ansi = true, is_net = false, node_id = 14 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !talos.event}> {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.a", referenced_symbol = @root::@top_i::@top_b::@a, semantic_type = !talos.event}> {}
              talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.b", referenced_symbol = @root::@top_i::@top_b::@b, semantic_type = !talos.event}> {}
            }
          }
          talos.sv.symbol.instance_body @effect_b <{hierarchical_name = "top.effect", name = "child", node_id = 18 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
            talos.sv.symbol.port @effect_p <{direction = 0 : i32, hierarchical_name = "top.effect.wake", name = "wake", node_id = 19 : i64, semantic_type = !talos.event}> {}
            talos.sv.symbol.variable @effect_v <{hierarchical_name = "top.effect.wake", lifetime = 1 : i32, name = "wake", node_id = 20 : i64, semantic_type = !talos.event}> {}
          }
        }
      }
    }
  }
}

// CHECK-DAG: computed event input startup dependency has unresolved call effects
// CHECK-DAG: computed event input actual is not a side-effect-free event expression
