// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @child <{definition_kind = 0 : i32, name = "child", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @top_i <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @top_b <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.parameter @SELECT <{constant_value = "1'b1", hierarchical_name = "top.SELECT", name = "SELECT", node_id = 16 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 6 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.instance @dut <{hierarchical_name = "top.dut", name = "dut", node_id = 7 : i64, referenced_path = "child", referenced_symbol = @child}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "wake", formal_ordinal = 0 : i64, formal_path = "top.dut.wake", formal_symbol = @root::@top_i::@top_b::@dut::@child_b::@wake_p, formal_type = !talos.event, internal_path = "top.dut.wake", internal_symbol = @root::@top_i::@top_b::@dut::@child_b::@wake_v, is_ansi = true, is_net = false, node_id = 8 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 9 : i64, semantic_type = !talos.event}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.SELECT", referenced_symbol = @root::@top_i::@top_b::@SELECT, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {folded_constant = "1'b1"} {}
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.a", referenced_symbol = @root::@top_i::@top_b::@a, semantic_type = !talos.event}> {}
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.b", referenced_symbol = @root::@top_i::@top_b::@b, semantic_type = !talos.event}> {}
            }
          }
          talos.sv.symbol.instance_body @child_b <{hierarchical_name = "top.dut", name = "child", node_id = 13 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
            talos.sv.symbol.port @wake_p <{direction = 0 : i32, hierarchical_name = "top.dut.wake", name = "wake", node_id = 14 : i64, semantic_type = !talos.event}> {}
            talos.sv.symbol.variable @wake_v <{hierarchical_name = "top.dut.wake", lifetime = 1 : i32, name = "wake", node_id = 15 : i64, semantic_type = !talos.event}> {}
            talos.sv.symbol.variable @SELECT <{hierarchical_name = "top.dut.SELECT", lifetime = 1 : i32, name = "SELECT", node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          }
        }
      }
    }
  }
}

// CHECK: simulation.code_unit.decl {{.*}} port_initialize
// CHECK: simulation.func private @unit_0
// CHECK-SAME: entry_kind = 11 : i32
// CHECK-NOT: simulation.suspend.change
// CHECK-NOT: talos.sv.
