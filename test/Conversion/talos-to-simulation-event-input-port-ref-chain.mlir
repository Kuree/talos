// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

// A whole-event ref alias is the same live cell under a second path. The
// child-written input fed through that alias must remain PortInput, and its
// initial publication must precede the child's event wait.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @child <{definition_kind = 0 : i32, hierarchical_name = "child", name = "child", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @relay <{definition_kind = 0 : i32, hierarchical_name = "relay", name = "relay", node_id = 1 : i64}> {}
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 2 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.instance @top_i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @top_b <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @source <{hierarchical_name = "top.source", lifetime = 1 : i32, name = "source", node_id = 6 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.variable @mutable <{hierarchical_name = "top.mutable", lifetime = 1 : i32, name = "mutable", node_id = 7 : i64, semantic_type = !talos.event}> {
          talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.source", referenced_symbol = @root::@top_i::@top_b::@source, semantic_type = !talos.event}> {}
        }
        talos.sv.symbol.instance @dut <{hierarchical_name = "top.dut", is_uninstantiated = false, name = "dut", node_id = 9 : i64, referenced_path = "relay", referenced_symbol = @relay}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 3 : i32, formal_name = "shared", formal_ordinal = 0 : i64, formal_path = "top.dut.shared", formal_symbol = @root::@top_i::@top_b::@dut::@relay_b::@shared_p, formal_type = !talos.event, internal_path = "top.dut.shared", internal_symbol = @root::@top_i::@top_b::@dut::@relay_b::@shared_v, is_ansi = true, is_net = false, node_id = 10 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.mutable", referenced_symbol = @root::@top_i::@top_b::@mutable, semantic_type = !talos.event}> {}
          }
          talos.sv.symbol.instance_body @relay_b <{hierarchical_name = "top.dut", name = "relay", node_id = 12 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @shared_p <{direction = 3 : i32, hierarchical_name = "top.dut.shared", name = "shared", node_id = 13 : i64, semantic_type = !talos.event}> {}
            talos.sv.symbol.variable @shared_v <{hierarchical_name = "top.dut.shared", lifetime = 1 : i32, name = "shared", node_id = 14 : i64, semantic_type = !talos.event}> {}
            talos.sv.symbol.instance @sink <{hierarchical_name = "top.dut.sink", is_uninstantiated = false, name = "sink", node_id = 15 : i64, referenced_path = "child", referenced_symbol = @child}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "wake", formal_ordinal = 0 : i64, formal_path = "top.dut.sink.wake", formal_symbol = @root::@top_i::@top_b::@dut::@relay_b::@sink::@child_b::@wake_p, formal_type = !talos.event, internal_path = "top.dut.sink.wake", internal_symbol = @root::@top_i::@top_b::@dut::@relay_b::@sink::@child_b::@wake_v, is_ansi = true, is_net = false, node_id = 16 : i64, provenance = 0 : i32}> {
              } {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.dut.shared", referenced_symbol = @root::@top_i::@top_b::@dut::@relay_b::@shared_v, semantic_type = !talos.event}> {}
              }
              talos.sv.symbol.instance_body @child_b <{hierarchical_name = "top.dut.sink", name = "child", node_id = 18 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @wake_p <{direction = 0 : i32, hierarchical_name = "top.dut.sink.wake", name = "wake", node_id = 19 : i64, semantic_type = !talos.event}> {}
                talos.sv.symbol.variable @wake_v <{hierarchical_name = "top.dut.sink.wake", lifetime = 1 : i32, name = "wake", node_id = 20 : i64, semantic_type = !talos.event}> {}
                talos.sv.symbol.variable @local <{hierarchical_name = "top.dut.sink.local", lifetime = 1 : i32, name = "local", node_id = 21 : i64, semantic_type = !talos.event}> {}
                talos.sv.symbol.procedural_block @write <{hierarchical_name = "top.dut.sink", node_id = 22 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                  talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !talos.event}> {
                      talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.dut.sink.wake", referenced_symbol = @root::@top_i::@top_b::@dut::@relay_b::@sink::@child_b::@wake_v, semantic_type = !talos.event}> {}
                      talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.dut.sink.local", referenced_symbol = @root::@top_i::@top_b::@dut::@relay_b::@sink::@child_b::@local, semantic_type = !talos.event}> {}
                    }
                  }
                }
                talos.sv.symbol.procedural_block @wait <{hierarchical_name = "top.dut.sink", node_id = 27 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                  talos.sv.statement.timed <{node_id = 28 : i64}> {
                    talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 29 : i64}> {
                      talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.dut.sink.wake", referenced_symbol = @root::@top_i::@top_b::@dut::@relay_b::@sink::@child_b::@wake_v, semantic_type = !talos.event}> {}
                    }
                    talos.sv.statement.empty <{node_id = 31 : i64}> {}
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.code_unit.decl {{.*}} port_input hierarchy "top.dut.sink.$port_connection_0"
// CHECK: simulation.spawn @unit_3
// CHECK: simulation.spawn @unit_2
// CHECK: simulation.func private @unit_2({{.*}}entry_kind = 3 : i32
// CHECK: simulation.func private @unit_3({{.*}}!simulation.ref<!simulation.event>{{.*}}!simulation.ref<!simulation.event>{{.*}}entry_kind = 9 : i32
// CHECK-NOT: talos.sv.
