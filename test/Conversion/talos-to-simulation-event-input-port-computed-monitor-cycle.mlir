// RUN: not talos-opt %s '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s

module {
  talos.sv.symbol.definition @leaf <{definition_kind = 0 : i32, name = "leaf", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @mid <{definition_kind = 0 : i32, name = "mid", node_id = 1 : i64}> {}
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, name = "top", node_id = 2 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.instance @top_i <{hierarchical_name = "top", name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @top_b <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @source <{hierarchical_name = "top.source", lifetime = 1 : i32, name = "source", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 7 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 8 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.instance @m <{hierarchical_name = "top.m", name = "m", node_id = 9 : i64, referenced_path = "mid", referenced_symbol = @mid}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "sel", formal_ordinal = 0 : i64, formal_path = "top.m.sel", formal_symbol = @root::@top_i::@top_b::@m::@mid_b::@sel_p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.m.sel", internal_symbol = @root::@top_i::@top_b::@m::@mid_b::@sel_v, is_ansi = true, is_net = false, node_id = 10 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.source", referenced_symbol = @root::@top_i::@top_b::@source, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          }
          talos.sv.symbol.instance_body @mid_b <{hierarchical_name = "top.m", name = "mid", node_id = 12 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
            talos.sv.symbol.port @sel_p <{direction = 0 : i32, hierarchical_name = "top.m.sel", name = "sel", node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
            talos.sv.symbol.variable @sel_v <{hierarchical_name = "top.m.sel", lifetime = 1 : i32, name = "sel", node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
            talos.sv.symbol.instance @l <{hierarchical_name = "top.m.l", name = "l", node_id = 15 : i64, referenced_path = "leaf", referenced_symbol = @leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "wake", formal_ordinal = 0 : i64, formal_path = "top.m.l.wake", formal_symbol = @root::@top_i::@top_b::@m::@mid_b::@l::@leaf_b::@wake_p, formal_type = !talos.event, internal_path = "top.m.l.wake", internal_symbol = @root::@top_i::@top_b::@m::@mid_b::@l::@leaf_b::@wake_v, is_ansi = true, is_net = false, node_id = 16 : i64, provenance = 0 : i32}> {
              } {
                talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 17 : i64, semantic_type = !talos.event}> {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.m.sel", referenced_symbol = @root::@top_i::@top_b::@m::@mid_b::@sel_v, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                  talos.sv.expression.hierarchical_value <{node_id = 19 : i64, referenced_path = "top.a", referenced_symbol = @root::@top_i::@top_b::@a, semantic_type = !talos.event}> {}
                  talos.sv.expression.hierarchical_value <{node_id = 20 : i64, referenced_path = "top.b", referenced_symbol = @root::@top_i::@top_b::@b, semantic_type = !talos.event}> {}
                }
              }
              talos.sv.symbol.instance_body @leaf_b <{hierarchical_name = "top.m.l", name = "leaf", node_id = 21 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
                talos.sv.symbol.port @wake_p <{direction = 0 : i32, hierarchical_name = "top.m.l.wake", name = "wake", node_id = 22 : i64, semantic_type = !talos.event}> {}
                talos.sv.symbol.variable @wake_v <{hierarchical_name = "top.m.l.wake", lifetime = 1 : i32, name = "wake", node_id = 23 : i64, semantic_type = !talos.event}> {}
              }
            }
            talos.sv.symbol.clocking_block @cb <{hierarchical_name = "top.m.cb", is_default = true, is_global = false, name = "cb", node_id = 24 : i64}> attributes {clocking_event_list, clocking_event_monitor} {
              talos.sv.timing.event_list <{event_count = 2 : i64, node_id = 25 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 26 : i64}> {
                  talos.sv.expression.hierarchical_value <{node_id = 27 : i64, referenced_path = "top.m.l.wake", referenced_symbol = @root::@top_i::@top_b::@m::@mid_b::@l::@leaf_b::@wake_v, semantic_type = !talos.event}> {}
                }
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 28 : i64}> {
                  talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.m.sel", referenced_symbol = @root::@top_i::@top_b::@m::@mid_b::@sel_v, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: computed event input startup dependency is cyclic through this event control
