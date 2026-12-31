// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s6.enable <{hierarchical_name = "top.enable", lifetime = 1 : i32, name = "enable", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s9.tick <{hierarchical_name = "top.tick", lifetime = 1 : i32, name = "tick", node_id = 23 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.clocking_block @s7.cb <{hierarchical_name = "top.cb", is_default = true, is_global = false, name = "cb", node_id = 7 : i64}> attributes {clocking_event_monitor} {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 8 : i64}> {
            talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 5 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.enable", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.enable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
            }
          }
        }
        talos.sv.symbol.clocking_block @s10.cb_named <{hierarchical_name = "top.cb_named", is_default = false, is_global = false, name = "cb_named", node_id = 24 : i64}> attributes {clocking_event_monitor} {
          talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = true, node_id = 25 : i64}> {
            talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.tick", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.tick, semantic_type = !talos.event}> attributes {is_signed = false} {}
            talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.enable", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.enable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 13 : i64}> {
            talos.sv.statement.list <{node_id = 14 : i64}> {
              talos.sv.statement.timed <{node_id = 15 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 16 : i64}> {
                  talos.sv.expression.arbitrary_symbol <{node_id = 17 : i64, referenced_path = "top.cb", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.cb, semantic_type = !talos.void}> attributes {clocking_block_event, clocking_event_edge = 0 : i32, clocking_event_monitor, clocking_event_path = "top.cb", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s7.cb, is_signed = false} {}
                }
                talos.sv.statement.empty <{node_id = 18 : i64}> {}
              }
              talos.sv.statement.timed <{node_id = 19 : i64}> {
                talos.sv.timing.cycle_delay <{node_id = 20 : i64}> attributes {clocking_event_edge = 0 : i32, clocking_event_monitor, clocking_event_path = "top.cb", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s7.cb} {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
                talos.sv.statement.empty <{node_id = 22 : i64}> {}
              }
              talos.sv.statement.timed <{node_id = 28 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 29 : i64}> {
                  talos.sv.expression.arbitrary_symbol <{node_id = 30 : i64, referenced_path = "top.cb_named", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.cb_named, semantic_type = !talos.void}> attributes {clocking_block_event, clocking_event_edge = 0 : i32, clocking_event_monitor, clocking_event_path = "top.cb_named", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s10.cb_named, is_signed = false} {}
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

// A computed event expression is evaluated once by a shared monitor. All
// consumers wait on the event descriptor published by that monitor.
// The design has no process that waits for a clocking event, so this one takes
// no seed from it (IEEE 1800-2023 18.14.1).
// CHECK: simulation.func private @unit_0({{.*}}schedule.detached_random{{.*}}simulation.clocking_event_monitor_path = "top.cb"
// CHECK: simulation.observer.bind
// CHECK: simulation.suspend.observe %{{.*}} conditions 0 edges [1] indices [-1]
// CHECK: simulation.event.trigger %{{.*}} nonblocking = false

// Named events with iff use the same monitor path; the event pulse is the
// primary occurrence and the condition gates publication.
// CHECK: simulation.func private @unit_1({{.*}}simulation.clocking_event_monitor_path = "top.cb_named"
// CHECK: simulation.observer.bind {{.*}}schedule.event_primary
// CHECK: simulation.suspend.observe %{{.*}} conditions 1 edges [0] indices [0]
// CHECK: simulation.event.trigger %{{.*}} nonblocking = false

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-COUNT-3: simulation.suspend.event %{{[^ ]+}} {{.*}}resume_region = 9 : i32
// CHECK-NOT: talos.sv.
