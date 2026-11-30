// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.bus <{definition_kind = 1 : i32, hierarchical_name = "bus", name = "bus", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> {}
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s6.b <{hierarchical_name = "top.b", is_uninstantiated = false, name = "b", node_id = 6 : i64, referenced_path = "bus", referenced_symbol = @s0.bus}> {
          talos.sv.symbol.instance_body @s7.bus <{hierarchical_name = "top.b", name = "bus", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.b} {
            talos.sv.symbol.variable @s8.clk <{hierarchical_name = "top.b.clk", lifetime = 1 : i32, name = "clk", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
            talos.sv.symbol.variable @s9.reset_n <{hierarchical_name = "top.b.reset_n", lifetime = 1 : i32, name = "reset_n", node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
            talos.sv.symbol.clocking_block @s10.cb <{hierarchical_name = "top.b.cb", is_default = false, is_global = false, name = "cb", node_id = 10 : i64}> attributes {clocking_event_list} {
              talos.sv.timing.event_list <{event_count = 2 : i64, node_id = 11 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 12 : i64}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.b.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.b::@s7.bus::@s8.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                  talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.b.reset_n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.b::@s7.bus::@s9.reset_n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                }
                talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = false, node_id = 14 : i64}> {
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.b.reset_n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.b::@s7.bus::@s9.reset_n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s11.other <{hierarchical_name = "top.other", is_uninstantiated = false, name = "other", node_id = 16 : i64, referenced_path = "bus", referenced_symbol = @s0.bus}> {
          talos.sv.symbol.instance_body @s12.bus <{hierarchical_name = "top.other", name = "bus", node_id = 17 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.b} {
            talos.sv.symbol.variable @s13.clk <{hierarchical_name = "top.other.clk", lifetime = 1 : i32, name = "clk", node_id = 18 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
            talos.sv.symbol.variable @s14.reset_n <{hierarchical_name = "top.other.reset_n", lifetime = 1 : i32, name = "reset_n", node_id = 19 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
            talos.sv.symbol.clocking_block @s15.cb <{hierarchical_name = "top.other.cb", is_default = false, is_global = false, name = "cb", node_id = 20 : i64}> attributes {clocking_event_list} {
              talos.sv.timing.event_list <{event_count = 2 : i64, node_id = 21 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 22 : i64}> {
                  talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.other.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s11.other::@s12.bus::@s13.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                  talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.other.reset_n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s11.other::@s12.bus::@s14.reset_n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                }
                talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = false, node_id = 24 : i64}> {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.other.reset_n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s11.other::@s12.bus::@s14.reset_n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s16.vif <{hierarchical_name = "top.vif", lifetime = 1 : i32, name = "vif", node_id = 26 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.b, "">}> {}
        talos.sv.symbol.procedural_block @s17 <{hierarchical_name = "top", node_id = 27 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 28 : i64}> {
            talos.sv.statement.list <{node_id = 29 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.b, "">}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s16.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.b, "">}> attributes {is_signed = false} {}
                  talos.sv.expression.arbitrary_symbol <{node_id = 33 : i64, referenced_path = "top.b", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.b, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.b, "">}> attributes {is_signed = false} {}
                }
              }
              talos.sv.statement.timed <{node_id = 34 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 35 : i64}> {
                  talos.sv.expression.member_access <{node_id = 36 : i64, referenced_path = "top.bus.cb", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s18.bus::@s21.cb, semantic_type = !talos.void}> attributes {is_signed = false, member_name = "cb", virtual_interface_clock_event_edge = 0 : i32, virtual_interface_clock_event_list, virtual_interface_clock_member = "cb", virtual_interface_clocking_block_event} {
                    talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s16.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.b, "">}> attributes {is_signed = false} {}
                  }
                }
                talos.sv.statement.empty <{node_id = 38 : i64}> {}
              }
              talos.sv.statement.timed <{node_id = 51 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = true, node_id = 52 : i64}> {
                  talos.sv.expression.member_access <{node_id = 53 : i64, referenced_path = "top.bus.cb", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s18.bus::@s21.cb, semantic_type = !talos.void}> attributes {is_signed = false, member_name = "cb", virtual_interface_clock_event_edge = 0 : i32, virtual_interface_clock_event_list, virtual_interface_clock_member = "cb", virtual_interface_clocking_block_event} {
                    talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s16.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.b, "">}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.member_access <{node_id = 55 : i64, referenced_path = "top.bus.reset_n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s18.bus::@s20.reset_n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false, member_name = "reset_n"} {
                    talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s16.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.b, "">}> attributes {is_signed = false} {}
                  }
                }
                talos.sv.statement.empty <{node_id = 57 : i64}> {}
              }
            }
          }
        }
        talos.sv.symbol.instance_body @s18.bus <{hierarchical_name = "top.bus", name = "bus", node_id = 39 : i64}> attributes {is_virtual_interface_type_instance = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.b} {
          talos.sv.symbol.variable @s19.clk <{hierarchical_name = "top.bus.clk", lifetime = 1 : i32, name = "clk", node_id = 40 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          talos.sv.symbol.variable @s20.reset_n <{hierarchical_name = "top.bus.reset_n", lifetime = 1 : i32, name = "reset_n", node_id = 41 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          talos.sv.symbol.clocking_block @s21.cb <{hierarchical_name = "top.bus.cb", is_default = false, is_global = false, name = "cb", node_id = 42 : i64}> attributes {clocking_event_list} {
            talos.sv.timing.event_list <{event_count = 2 : i64, node_id = 43 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 44 : i64}> {
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.bus.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s18.bus::@s19.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.bus.reset_n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s18.bus::@s20.reset_n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
              }
              talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = false, node_id = 46 : i64}> {
                talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.bus.reset_n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s18.bus::@s20.reset_n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
              }
            }
          }
        }
      }
    }
  }
}

// Every concrete interface owns an independent event descriptor and monitor.
// CHECK-DAG: simulation.scope.decl 2 {{.*}}hierarchy "top.b"{{.*}}simulation.virtual_interface_clock_events = [#simulation.virtual_interface_event<member = "cb", descriptor = 0>]
// CHECK-DAG: simulation.scope.decl 3 {{.*}}hierarchy "top.other"{{.*}}simulation.virtual_interface_clock_events = [#simulation.virtual_interface_event<member = "cb", descriptor = 1>]
// CHECK: simulation.func private @unit_0({{.*}}simulation.clocking_event_monitor_path = "top.b.cb"
// CHECK: simulation.suspend.observe %{{.*}} conditions 1 edges [1, 2] indices [0, -1]
// CHECK: simulation.event.trigger %{{.*}} nonblocking = false
// CHECK: simulation.func private @unit_1({{.*}}simulation.clocking_event_monitor_path = "top.other.cb"
// CHECK: simulation.suspend.observe %{{.*}} conditions 1 edges [1, 2] indices [0, -1]
// CHECK: simulation.event.trigger %{{.*}} nonblocking = false

// Virtual selection multiplexes the two event handles by interface scope and
// waits for the selected occurrence, resuming after Observed.
// The use-site iff gets a compact primary evaluator for the selected event.
// CHECK: observer hierarchy "unit_2.$clocking_event_primary.52"
// CHECK: simulation.event.triggered
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-DAG: %[[EVENT1:.*]] = simulation.context.event %{{.*}}[1]
// CHECK-DAG: %[[EVENT0:.*]] = simulation.context.event %{{.*}}[0]
// CHECK: %[[SCOPE:.*]] = simulation.virtual_interface.scope
// CHECK: cf.cond_br %{{.*}}, ^{{.*}}(%[[EVENT0]] : !simulation.event), ^{{.*}}
// CHECK: simulation.suspend.event %{{[^ ]+}} {{.*}}resume_region = 9 : i32
// CHECK: cf.cond_br %{{.*}}, ^{{.*}}(%[[EVENT1]] : !simulation.event), ^{{.*}}
// The additional iff remains a separate observer over the selected virtual
// interface and gates the published clocking event.
// CHECK: simulation.observer.bind {{.*}}schedule.event_primary
// CHECK: simulation.suspend.observe %{{.*}} conditions 1 edges [0] indices [0]
// CHECK-SAME: resume_region = 9 : i32
// CHECK-NOT: talos.sv.
