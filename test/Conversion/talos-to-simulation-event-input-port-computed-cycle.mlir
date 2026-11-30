// RUN: not talos-opt %s '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s

module {
  talos.sv.symbol.definition @child <{definition_kind = 0 : i32, name = "child", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @top_i <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @top_b <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @select <{hierarchical_name = "top.select", lifetime = 1 : i32, name = "select", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @other <{hierarchical_name = "top.other", lifetime = 1 : i32, name = "other", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 7 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 8 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.continuous_assign @to_select <{hierarchical_name = "top", node_id = 9 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.select", referenced_symbol = @root::@top_i::@top_b::@select, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.other", referenced_symbol = @root::@top_i::@top_b::@other, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          }
        }
        talos.sv.symbol.continuous_assign @to_other <{hierarchical_name = "top", node_id = 13 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.other", referenced_symbol = @root::@top_i::@top_b::@other, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
            talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.select", referenced_symbol = @root::@top_i::@top_b::@select, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          }
        }
        talos.sv.symbol.instance @dut <{hierarchical_name = "top.dut", name = "dut", node_id = 17 : i64, referenced_path = "child", referenced_symbol = @child}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "wake", formal_ordinal = 0 : i64, formal_path = "top.dut.wake", formal_symbol = @root::@top_i::@top_b::@dut::@child_b::@wake_p, formal_type = !talos.event, internal_path = "top.dut.wake", internal_symbol = @root::@top_i::@top_b::@dut::@child_b::@wake_v, is_ansi = true, is_net = false, node_id = 18 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 19 : i64, semantic_type = !talos.event}> {
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.select", referenced_symbol = @root::@top_i::@top_b::@select, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.a", referenced_symbol = @root::@top_i::@top_b::@a, semantic_type = !talos.event}> {}
              talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.b", referenced_symbol = @root::@top_i::@top_b::@b, semantic_type = !talos.event}> {}
            }
          }
          talos.sv.symbol.instance_body @child_b <{hierarchical_name = "top.dut", name = "child", node_id = 23 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
            talos.sv.symbol.port @wake_p <{direction = 0 : i32, hierarchical_name = "top.dut.wake", name = "wake", node_id = 24 : i64, semantic_type = !talos.event}> {}
            talos.sv.symbol.variable @wake_v <{hierarchical_name = "top.dut.wake", lifetime = 1 : i32, name = "wake", node_id = 25 : i64, semantic_type = !talos.event}> {}
          }
        }
      }
    }
  }
}

// CHECK: computed event input startup dependency is cyclic
