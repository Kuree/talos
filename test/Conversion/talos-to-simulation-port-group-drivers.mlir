// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s
// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=false | FileCheck %s --check-prefix=NETS --implicit-check-not='net.decl {{.*}}hierarchy "top.u_free'

// The ports in a group of connected nets stay nets where the strength, the delay
// or the kind of a net matters, or where a value comes from inside of an instance
// (IEEE 1800-2023 6.6, 10.3.4, 23.3.3.1, 28.7, 28.8). The control of a switch and
// the input of a gate are values. The group of top.free is not affected. The two
// sides of a port at a bidirectional switch are separate nets.

// A concatenation keeps the group test independent of whole-net sharing.
// CHECK-DAG: simulation.net.decl [[FREE:[0-9]+]] {{.*}}hierarchy "top.free"
// CHECK-DAG: simulation.port.decl {{.*}}source [[FREE]] net = true {{.*}}hierarchy "top.u_free.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[FREE]] net = true {{.*}}hierarchy "top.u_free.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_pulled.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_ground.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_feeble.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_slow.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_firm.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_up.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_gate.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_ta.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_ta.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_tb.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "top.u_tc.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_ma.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_mb.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "top.u_mc.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_al.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_bl.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_back.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.d.p"

// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u_pulled.p"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u_ground.p"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u_slow.p"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u_ta.p"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u_ta.l.p"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u_tb.p"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.d.p"

module {
  talos.sv.symbol.definition @s0.drives <{definition_kind = 0 : i32, hierarchical_name = "drives", name = "drives", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 1 : i64}> {
  }
  talos.sv.symbol.definition @s2.mid <{definition_kind = 0 : i32, hierarchical_name = "mid", name = "mid", node_id = 2 : i64}> {
  }
  talos.sv.symbol.definition @s3.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
  }
  talos.sv.symbol.root @s4.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 4 : i64}> {
    talos.sv.symbol.compilation_unit @s5 <{hierarchical_name = "$unit", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s6.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 6 : i64, referenced_path = "top", referenced_symbol = @s3.top}> {
      talos.sv.symbol.instance_body @s7.top <{hierarchical_name = "top", name = "top", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s8.free <{hierarchical_name = "top.free", is_implicit = false, name = "free", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s9.u_free <{hierarchical_name = "top.u_free", is_uninstantiated = false, name = "u_free", node_id = 9 : i64, referenced_path = "mid", referenced_symbol = @s2.mid}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_free.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s9.u_free::@s10.mid::@s11.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_free.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s9.u_free::@s10.mid::@s12.p, is_ansi = true, is_net = true, node_id = 10 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.free", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s10.mid <{hierarchical_name = "top.u_free", name = "mid", node_id = 12 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s11.p <{direction = 0 : i32, hierarchical_name = "top.u_free.p", name = "p", node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s12.p <{hierarchical_name = "top.u_free.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.instance @s13.l <{hierarchical_name = "top.u_free.l", is_uninstantiated = false, name = "l", node_id = 15 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_free.l.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s9.u_free::@s10.mid::@s13.l::@s14.leaf::@s15.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_free.l.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s9.u_free::@s10.mid::@s13.l::@s14.leaf::@s16.p, is_ansi = true, is_net = true, node_id = 16 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
              } {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.u_free.p", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s9.u_free::@s10.mid::@s12.p, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.instance_body @s14.leaf <{hierarchical_name = "top.u_free.l", name = "leaf", node_id = 18 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s15.p <{direction = 0 : i32, hierarchical_name = "top.u_free.l.p", name = "p", node_id = 19 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.symbol.net @s16.p <{hierarchical_name = "top.u_free.l.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 20 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
                }
              }
            }
          }
        }
        talos.sv.symbol.net @s17.pulled <{hierarchical_name = "top.pulled", is_implicit = false, name = "pulled", net_kind = 8 : i32, node_id = 21 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s18.u_pulled <{hierarchical_name = "top.u_pulled", is_uninstantiated = false, name = "u_pulled", node_id = 22 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_pulled.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s18.u_pulled::@s19.leaf::@s20.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_pulled.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s18.u_pulled::@s19.leaf::@s21.p, is_ansi = true, is_net = true, node_id = 23 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.pulled", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s17.pulled, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s19.leaf <{hierarchical_name = "top.u_pulled", name = "leaf", node_id = 25 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s20.p <{direction = 0 : i32, hierarchical_name = "top.u_pulled.p", name = "p", node_id = 26 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s21.p <{hierarchical_name = "top.u_pulled.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 27 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s22.ground <{hierarchical_name = "top.ground", is_implicit = false, name = "ground", net_kind = 10 : i32, node_id = 28 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s23.u_ground <{hierarchical_name = "top.u_ground", is_uninstantiated = false, name = "u_ground", node_id = 29 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_ground.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s23.u_ground::@s24.leaf::@s25.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_ground.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s23.u_ground::@s24.leaf::@s26.p, is_ansi = true, is_net = true, node_id = 30 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.ground", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s22.ground, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s24.leaf <{hierarchical_name = "top.u_ground", name = "leaf", node_id = 32 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s25.p <{direction = 0 : i32, hierarchical_name = "top.u_ground.p", name = "p", node_id = 33 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s26.p <{hierarchical_name = "top.u_ground.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 34 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s27.feeble <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "top.feeble", is_implicit = false, name = "feeble", net_kind = 1 : i32, node_id = 35 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.free", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.instance @s28.u_feeble <{hierarchical_name = "top.u_feeble", is_uninstantiated = false, name = "u_feeble", node_id = 37 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_feeble.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s28.u_feeble::@s29.leaf::@s30.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_feeble.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s28.u_feeble::@s29.leaf::@s31.p, is_ansi = true, is_net = true, node_id = 38 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 500 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.feeble", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s27.feeble, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s29.leaf <{hierarchical_name = "top.u_feeble", name = "leaf", node_id = 40 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s30.p <{direction = 0 : i32, hierarchical_name = "top.u_feeble.p", name = "p", node_id = 41 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s31.p <{hierarchical_name = "top.u_feeble.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 42 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s32.slow <{delay_fs = array<i64: 3000000>, hierarchical_name = "top.slow", is_implicit = false, name = "slow", net_kind = 1 : i32, node_id = 43 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.free", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
          talos.sv.timing.delay <{node_id = 45 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 46 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            }
          }
        }
        talos.sv.symbol.instance @s33.u_slow <{hierarchical_name = "top.u_slow", is_uninstantiated = false, name = "u_slow", node_id = 47 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_slow.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s33.u_slow::@s34.leaf::@s35.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_slow.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s33.u_slow::@s34.leaf::@s36.p, is_ansi = true, is_net = true, node_id = 48 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.slow", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s32.slow, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s34.leaf <{hierarchical_name = "top.u_slow", name = "leaf", node_id = 50 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s35.p <{direction = 0 : i32, hierarchical_name = "top.u_slow.p", name = "p", node_id = 51 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s36.p <{hierarchical_name = "top.u_slow.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 52 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s37.firm <{hierarchical_name = "top.firm", is_implicit = false, name = "firm", net_kind = 1 : i32, node_id = 53 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.continuous_assign @s38 <{drive_strength0 = 2 : i32, drive_strength1 = 2 : i32, hierarchical_name = "top", node_id = 54 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.firm", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s37.firm, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.free", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.instance @s39.u_firm <{hierarchical_name = "top.u_firm", is_uninstantiated = false, name = "u_firm", node_id = 58 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_firm.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s39.u_firm::@s40.leaf::@s41.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_firm.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s39.u_firm::@s40.leaf::@s42.p, is_ansi = true, is_net = true, node_id = 59 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 501 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.firm", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s37.firm, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s40.leaf <{hierarchical_name = "top.u_firm", name = "leaf", node_id = 61 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s41.p <{direction = 0 : i32, hierarchical_name = "top.u_firm.p", name = "p", node_id = 62 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s42.p <{hierarchical_name = "top.u_firm.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 63 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s43.up <{hierarchical_name = "top.up", is_implicit = false, name = "up", net_kind = 1 : i32, node_id = 64 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.primitive_instance @s44 <{hierarchical_name = "top", node_id = 65 : i64}> attributes {primitive_name = "pullup", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 66 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.up", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s43.up, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.empty_argument <{node_id = 68 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.instance @s45.u_up <{hierarchical_name = "top.u_up", is_uninstantiated = false, name = "u_up", node_id = 69 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_up.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s45.u_up::@s46.leaf::@s47.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_up.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s45.u_up::@s46.leaf::@s48.p, is_ansi = true, is_net = true, node_id = 70 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 502 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 71 : i64, referenced_path = "top.up", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s43.up, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s46.leaf <{hierarchical_name = "top.u_up", name = "leaf", node_id = 72 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s47.p <{direction = 0 : i32, hierarchical_name = "top.u_up.p", name = "p", node_id = 73 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s48.p <{hierarchical_name = "top.u_up.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 74 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s49.gate <{hierarchical_name = "top.gate", is_implicit = false, name = "gate", net_kind = 1 : i32, node_id = 75 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.primitive_instance @s50 <{hierarchical_name = "top", node_id = 76 : i64}> attributes {primitive_name = "and", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 77 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 78 : i64, referenced_path = "top.gate", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s49.gate, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.empty_argument <{node_id = 79 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.free", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
          talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "top.free", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.instance @s51.u_gate <{hierarchical_name = "top.u_gate", is_uninstantiated = false, name = "u_gate", node_id = 82 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_gate.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s51.u_gate::@s52.leaf::@s53.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_gate.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s51.u_gate::@s52.leaf::@s54.p, is_ansi = true, is_net = true, node_id = 83 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 503 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "top.gate", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s49.gate, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s52.leaf <{hierarchical_name = "top.u_gate", name = "leaf", node_id = 85 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s53.p <{direction = 0 : i32, hierarchical_name = "top.u_gate.p", name = "p", node_id = 86 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s54.p <{hierarchical_name = "top.u_gate.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 87 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s55.ta <{hierarchical_name = "top.ta", is_implicit = false, name = "ta", net_kind = 1 : i32, node_id = 88 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s56.tb <{hierarchical_name = "top.tb", is_implicit = false, name = "tb", net_kind = 1 : i32, node_id = 89 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s57.tc <{hierarchical_name = "top.tc", is_implicit = false, name = "tc", net_kind = 1 : i32, node_id = 90 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.primitive_instance @s58 <{hierarchical_name = "top", node_id = 91 : i64}> attributes {primitive_name = "tranif1", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 92 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "top.ta", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s55.ta, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.empty_argument <{node_id = 94 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 95 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "top.tb", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s56.tb, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.empty_argument <{node_id = 97 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.expression.named_value <{node_id = 98 : i64, referenced_path = "top.tc", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s57.tc, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.instance @s59.u_ta <{hierarchical_name = "top.u_ta", is_uninstantiated = false, name = "u_ta", node_id = 99 : i64, referenced_path = "mid", referenced_symbol = @s2.mid}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_ta.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s59.u_ta::@s60.mid::@s61.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_ta.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s59.u_ta::@s60.mid::@s62.p, is_ansi = true, is_net = true, node_id = 100 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 101 : i64, referenced_path = "top.ta", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s55.ta, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s60.mid <{hierarchical_name = "top.u_ta", name = "mid", node_id = 102 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s61.p <{direction = 0 : i32, hierarchical_name = "top.u_ta.p", name = "p", node_id = 103 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s62.p <{hierarchical_name = "top.u_ta.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 104 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.instance @s63.l <{hierarchical_name = "top.u_ta.l", is_uninstantiated = false, name = "l", node_id = 105 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_ta.l.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s59.u_ta::@s60.mid::@s63.l::@s64.leaf::@s65.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_ta.l.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s59.u_ta::@s60.mid::@s63.l::@s64.leaf::@s66.p, is_ansi = true, is_net = true, node_id = 106 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
              } {
                talos.sv.expression.named_value <{node_id = 107 : i64, referenced_path = "top.u_ta.p", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s59.u_ta::@s60.mid::@s62.p, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.instance_body @s64.leaf <{hierarchical_name = "top.u_ta.l", name = "leaf", node_id = 108 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s65.p <{direction = 0 : i32, hierarchical_name = "top.u_ta.l.p", name = "p", node_id = 109 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.symbol.net @s66.p <{hierarchical_name = "top.u_ta.l.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 110 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s67.u_tb <{hierarchical_name = "top.u_tb", is_uninstantiated = false, name = "u_tb", node_id = 111 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_tb.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s67.u_tb::@s68.leaf::@s69.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_tb.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s67.u_tb::@s68.leaf::@s70.p, is_ansi = true, is_net = true, node_id = 112 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "top.tb", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s56.tb, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s68.leaf <{hierarchical_name = "top.u_tb", name = "leaf", node_id = 114 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s69.p <{direction = 0 : i32, hierarchical_name = "top.u_tb.p", name = "p", node_id = 115 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s70.p <{hierarchical_name = "top.u_tb.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 116 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.instance @s71.u_tc <{hierarchical_name = "top.u_tc", is_uninstantiated = false, name = "u_tc", node_id = 117 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_tc.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s71.u_tc::@s72.leaf::@s73.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_tc.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s71.u_tc::@s72.leaf::@s74.p, is_ansi = true, is_net = true, node_id = 118 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 504 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 119 : i64, referenced_path = "top.tc", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s57.tc, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s72.leaf <{hierarchical_name = "top.u_tc", name = "leaf", node_id = 120 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s73.p <{direction = 0 : i32, hierarchical_name = "top.u_tc.p", name = "p", node_id = 121 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s74.p <{hierarchical_name = "top.u_tc.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 122 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s75.ma <{hierarchical_name = "top.ma", is_implicit = false, name = "ma", net_kind = 1 : i32, node_id = 123 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s76.mb <{hierarchical_name = "top.mb", is_implicit = false, name = "mb", net_kind = 1 : i32, node_id = 124 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s77.mc <{hierarchical_name = "top.mc", is_implicit = false, name = "mc", net_kind = 1 : i32, node_id = 125 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.primitive_instance @s78 <{hierarchical_name = "top", node_id = 126 : i64}> attributes {primitive_name = "nmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 127 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 128 : i64, referenced_path = "top.ma", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s75.ma, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.empty_argument <{node_id = 129 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.expression.named_value <{node_id = 130 : i64, referenced_path = "top.mb", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s76.mb, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
          talos.sv.expression.named_value <{node_id = 131 : i64, referenced_path = "top.mc", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s77.mc, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.instance @s79.u_ma <{hierarchical_name = "top.u_ma", is_uninstantiated = false, name = "u_ma", node_id = 132 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_ma.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s79.u_ma::@s80.leaf::@s81.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_ma.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s79.u_ma::@s80.leaf::@s82.p, is_ansi = true, is_net = true, node_id = 133 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 505 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "top.ma", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s75.ma, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s80.leaf <{hierarchical_name = "top.u_ma", name = "leaf", node_id = 135 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s81.p <{direction = 0 : i32, hierarchical_name = "top.u_ma.p", name = "p", node_id = 136 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s82.p <{hierarchical_name = "top.u_ma.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 137 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.instance @s83.u_mb <{hierarchical_name = "top.u_mb", is_uninstantiated = false, name = "u_mb", node_id = 138 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_mb.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s83.u_mb::@s84.leaf::@s85.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_mb.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s83.u_mb::@s84.leaf::@s86.p, is_ansi = true, is_net = true, node_id = 139 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 506 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 140 : i64, referenced_path = "top.mb", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s76.mb, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s84.leaf <{hierarchical_name = "top.u_mb", name = "leaf", node_id = 141 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s85.p <{direction = 0 : i32, hierarchical_name = "top.u_mb.p", name = "p", node_id = 142 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s86.p <{hierarchical_name = "top.u_mb.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 143 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.instance @s87.u_mc <{hierarchical_name = "top.u_mc", is_uninstantiated = false, name = "u_mc", node_id = 144 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_mc.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s87.u_mc::@s88.leaf::@s89.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_mc.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s87.u_mc::@s88.leaf::@s90.p, is_ansi = true, is_net = true, node_id = 145 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 507 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 146 : i64, referenced_path = "top.mc", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s77.mc, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s88.leaf <{hierarchical_name = "top.u_mc", name = "leaf", node_id = 147 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s89.p <{direction = 0 : i32, hierarchical_name = "top.u_mc.p", name = "p", node_id = 148 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s90.p <{hierarchical_name = "top.u_mc.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 149 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s91.al <{hierarchical_name = "top.al", is_implicit = false, name = "al", net_kind = 1 : i32, node_id = 150 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s92.bl <{hierarchical_name = "top.bl", is_implicit = false, name = "bl", net_kind = 1 : i32, node_id = 151 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net_alias @s93 <{hierarchical_name = "top", node_id = 152 : i64}> {
          talos.sv.expression.named_value <{node_id = 153 : i64, referenced_path = "top.al", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s91.al, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
          talos.sv.expression.named_value <{node_id = 154 : i64, referenced_path = "top.bl", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s92.bl, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.instance @s94.u_al <{hierarchical_name = "top.u_al", is_uninstantiated = false, name = "u_al", node_id = 155 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_al.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s94.u_al::@s95.leaf::@s96.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_al.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s94.u_al::@s95.leaf::@s97.p, is_ansi = true, is_net = true, node_id = 156 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 508 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 157 : i64, referenced_path = "top.al", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s91.al, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s95.leaf <{hierarchical_name = "top.u_al", name = "leaf", node_id = 158 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s96.p <{direction = 0 : i32, hierarchical_name = "top.u_al.p", name = "p", node_id = 159 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s97.p <{hierarchical_name = "top.u_al.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 160 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.instance @s98.u_bl <{hierarchical_name = "top.u_bl", is_uninstantiated = false, name = "u_bl", node_id = 161 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_bl.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s98.u_bl::@s99.leaf::@s100.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_bl.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s98.u_bl::@s99.leaf::@s101.p, is_ansi = true, is_net = true, node_id = 162 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 509 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 163 : i64, referenced_path = "top.bl", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s92.bl, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s99.leaf <{hierarchical_name = "top.u_bl", name = "leaf", node_id = 164 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s100.p <{direction = 0 : i32, hierarchical_name = "top.u_bl.p", name = "p", node_id = 165 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s101.p <{hierarchical_name = "top.u_bl.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 166 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s102.back <{hierarchical_name = "top.back", is_implicit = false, name = "back", net_kind = 1 : i32, node_id = 167 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s103.u_back <{hierarchical_name = "top.u_back", is_uninstantiated = false, name = "u_back", node_id = 168 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_back.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s103.u_back::@s104.leaf::@s105.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_back.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s103.u_back::@s104.leaf::@s106.p, is_ansi = true, is_net = true, node_id = 169 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 510 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 170 : i64, referenced_path = "top.back", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s102.back, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s104.leaf <{hierarchical_name = "top.u_back", name = "leaf", node_id = 171 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s105.p <{direction = 0 : i32, hierarchical_name = "top.u_back.p", name = "p", node_id = 172 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s106.p <{hierarchical_name = "top.u_back.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 173 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.instance @s107.d <{hierarchical_name = "top.d", is_uninstantiated = false, name = "d", node_id = 174 : i64, referenced_path = "drives", referenced_symbol = @s0.drives}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.d.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s107.d::@s108.drives::@s109.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.d.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s107.d::@s108.drives::@s110.p, is_ansi = true, is_net = true, node_id = 175 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.named_value <{node_id = 176 : i64, referenced_path = "top.back", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s102.back, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s108.drives <{hierarchical_name = "top.d", name = "drives", node_id = 177 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s109.p <{direction = 0 : i32, hierarchical_name = "top.d.p", name = "p", node_id = 178 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s110.p <{hierarchical_name = "top.d.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 179 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.continuous_assign @s111 <{hierarchical_name = "top.d", node_id = 180 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 181 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 182 : i64, referenced_path = "top.d.p", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s107.d::@s108.drives::@s110.p, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1'bz", node_id = 183 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

