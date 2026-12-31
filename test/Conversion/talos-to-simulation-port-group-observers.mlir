// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s

// The ports in a group of connected nets stay nets where a force, $countdrivers,
// %v, a format that is not known, a module path or a timing check uses one of the
// nets (IEEE 1800-2023 10.6.2, 21.2.1.4, 21.3.3, 30.4, 31.2, D.2). A force on a
// variable does not affect the ports that it is connected to, nor does a force
// that only reads a net.

// A concatenation keeps the group test independent of whole-net sharing.
// CHECK-DAG: simulation.net.decl [[FREE:[0-9]+]] {{.*}}hierarchy "top.free"
// CHECK-DAG: simulation.port.decl {{.*}}source [[FREE]] net = true {{.*}}hierarchy "top.u_free.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[FREE]] net = true {{.*}}hierarchy "top.u_free.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_forced.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_inner.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_inner.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_released.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_counted.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_shown.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_monitored.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_formatted.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.pp.a"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.pp.y"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_pa.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_py.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.c.d"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.c.c"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_cd.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_ck.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "top.u_variable.p"

module {
  talos.sv.symbol.definition @s0.chk <{definition_kind = 0 : i32, hierarchical_name = "chk", name = "chk", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 1 : i64}> {
  }
  talos.sv.symbol.definition @s2.mid <{definition_kind = 0 : i32, hierarchical_name = "mid", name = "mid", node_id = 2 : i64}> {
  }
  talos.sv.symbol.definition @s3.path <{definition_kind = 0 : i32, hierarchical_name = "path", name = "path", node_id = 3 : i64}> {
  }
  talos.sv.symbol.definition @s4.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
  }
  talos.sv.symbol.root @s5.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 5 : i64}> {
    talos.sv.symbol.compilation_unit @s6 <{hierarchical_name = "$unit", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s7.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 7 : i64, referenced_path = "top", referenced_symbol = @s4.top}> {
      talos.sv.symbol.instance_body @s8.top <{hierarchical_name = "top", name = "top", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s9.free <{hierarchical_name = "top.free", is_implicit = false, name = "free", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s10.u_free <{hierarchical_name = "top.u_free", is_uninstantiated = false, name = "u_free", node_id = 10 : i64, referenced_path = "mid", referenced_symbol = @s2.mid}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_free.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s10.u_free::@s11.mid::@s12.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_free.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s10.u_free::@s11.mid::@s13.p, is_ansi = true, is_net = true, node_id = 11 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.free", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s9.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s11.mid <{hierarchical_name = "top.u_free", name = "mid", node_id = 13 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s12.p <{direction = 0 : i32, hierarchical_name = "top.u_free.p", name = "p", node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s13.p <{hierarchical_name = "top.u_free.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 15 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.instance @s14.l <{hierarchical_name = "top.u_free.l", is_uninstantiated = false, name = "l", node_id = 16 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_free.l.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s10.u_free::@s11.mid::@s14.l::@s15.leaf::@s16.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_free.l.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s10.u_free::@s11.mid::@s14.l::@s15.leaf::@s17.p, is_ansi = true, is_net = true, node_id = 17 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
              } {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.u_free.p", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s10.u_free::@s11.mid::@s13.p, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.instance_body @s15.leaf <{hierarchical_name = "top.u_free.l", name = "leaf", node_id = 19 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s16.p <{direction = 0 : i32, hierarchical_name = "top.u_free.l.p", name = "p", node_id = 20 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.symbol.net @s17.p <{hierarchical_name = "top.u_free.l.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 21 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
                }
              }
            }
          }
        }
        talos.sv.symbol.net @s18.forced <{hierarchical_name = "top.forced", is_implicit = false, name = "forced", net_kind = 1 : i32, node_id = 22 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s19.u_forced <{hierarchical_name = "top.u_forced", is_uninstantiated = false, name = "u_forced", node_id = 23 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_forced.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s19.u_forced::@s20.leaf::@s21.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_forced.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s19.u_forced::@s20.leaf::@s22.p, is_ansi = true, is_net = true, node_id = 24 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 500 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.forced", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s18.forced, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s20.leaf <{hierarchical_name = "top.u_forced", name = "leaf", node_id = 26 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s21.p <{direction = 0 : i32, hierarchical_name = "top.u_forced.p", name = "p", node_id = 27 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s22.p <{hierarchical_name = "top.u_forced.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 28 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s23.inner <{hierarchical_name = "top.inner", is_implicit = false, name = "inner", net_kind = 1 : i32, node_id = 29 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s24.u_inner <{hierarchical_name = "top.u_inner", is_uninstantiated = false, name = "u_inner", node_id = 30 : i64, referenced_path = "mid", referenced_symbol = @s2.mid}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_inner.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s24.u_inner::@s25.mid::@s26.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_inner.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s24.u_inner::@s25.mid::@s27.p, is_ansi = true, is_net = true, node_id = 31 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 501 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.inner", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s23.inner, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s25.mid <{hierarchical_name = "top.u_inner", name = "mid", node_id = 33 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s26.p <{direction = 0 : i32, hierarchical_name = "top.u_inner.p", name = "p", node_id = 34 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s27.p <{hierarchical_name = "top.u_inner.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 35 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.instance @s28.l <{hierarchical_name = "top.u_inner.l", is_uninstantiated = false, name = "l", node_id = 36 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_inner.l.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s24.u_inner::@s25.mid::@s28.l::@s29.leaf::@s30.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_inner.l.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s24.u_inner::@s25.mid::@s28.l::@s29.leaf::@s31.p, is_ansi = true, is_net = true, node_id = 37 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
              } {
                talos.sv.expression.concatenation <{node_id = 502 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.u_inner.p", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s24.u_inner::@s25.mid::@s27.p, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.symbol.instance_body @s29.leaf <{hierarchical_name = "top.u_inner.l", name = "leaf", node_id = 39 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s30.p <{direction = 0 : i32, hierarchical_name = "top.u_inner.l.p", name = "p", node_id = 40 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.symbol.net @s31.p <{hierarchical_name = "top.u_inner.l.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 41 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
                }
              }
            }
          }
        }
        talos.sv.symbol.net @s32.released <{hierarchical_name = "top.released", is_implicit = false, name = "released", net_kind = 1 : i32, node_id = 42 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s33.u_released <{hierarchical_name = "top.u_released", is_uninstantiated = false, name = "u_released", node_id = 43 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_released.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s33.u_released::@s34.leaf::@s35.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_released.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s33.u_released::@s34.leaf::@s36.p, is_ansi = true, is_net = true, node_id = 44 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 503 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.released", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s32.released, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s34.leaf <{hierarchical_name = "top.u_released", name = "leaf", node_id = 46 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s35.p <{direction = 0 : i32, hierarchical_name = "top.u_released.p", name = "p", node_id = 47 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s36.p <{hierarchical_name = "top.u_released.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 48 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s37.counted <{hierarchical_name = "top.counted", is_implicit = false, name = "counted", net_kind = 1 : i32, node_id = 49 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s38.u_counted <{hierarchical_name = "top.u_counted", is_uninstantiated = false, name = "u_counted", node_id = 50 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_counted.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s38.u_counted::@s39.leaf::@s40.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_counted.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s38.u_counted::@s39.leaf::@s41.p, is_ansi = true, is_net = true, node_id = 51 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 504 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.counted", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s37.counted, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s39.leaf <{hierarchical_name = "top.u_counted", name = "leaf", node_id = 53 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s40.p <{direction = 0 : i32, hierarchical_name = "top.u_counted.p", name = "p", node_id = 54 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s41.p <{hierarchical_name = "top.u_counted.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 55 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s42.shown <{hierarchical_name = "top.shown", is_implicit = false, name = "shown", net_kind = 1 : i32, node_id = 56 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s43.u_shown <{hierarchical_name = "top.u_shown", is_uninstantiated = false, name = "u_shown", node_id = 57 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_shown.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s43.u_shown::@s44.leaf::@s45.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_shown.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s43.u_shown::@s44.leaf::@s46.p, is_ansi = true, is_net = true, node_id = 58 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 505 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.shown", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s42.shown, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s44.leaf <{hierarchical_name = "top.u_shown", name = "leaf", node_id = 60 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s45.p <{direction = 0 : i32, hierarchical_name = "top.u_shown.p", name = "p", node_id = 61 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s46.p <{hierarchical_name = "top.u_shown.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 62 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s47.monitored <{hierarchical_name = "top.monitored", is_implicit = false, name = "monitored", net_kind = 1 : i32, node_id = 63 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s48.u_monitored <{hierarchical_name = "top.u_monitored", is_uninstantiated = false, name = "u_monitored", node_id = 64 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_monitored.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s48.u_monitored::@s49.leaf::@s50.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_monitored.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s48.u_monitored::@s49.leaf::@s51.p, is_ansi = true, is_net = true, node_id = 65 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 506 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.monitored", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s47.monitored, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s49.leaf <{hierarchical_name = "top.u_monitored", name = "leaf", node_id = 67 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s50.p <{direction = 0 : i32, hierarchical_name = "top.u_monitored.p", name = "p", node_id = 68 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s51.p <{hierarchical_name = "top.u_monitored.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 69 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s52.formatted <{hierarchical_name = "top.formatted", is_implicit = false, name = "formatted", net_kind = 1 : i32, node_id = 70 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s53.u_formatted <{hierarchical_name = "top.u_formatted", is_uninstantiated = false, name = "u_formatted", node_id = 71 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_formatted.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s53.u_formatted::@s54.leaf::@s55.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_formatted.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s53.u_formatted::@s54.leaf::@s56.p, is_ansi = true, is_net = true, node_id = 72 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 507 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.formatted", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s52.formatted, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s54.leaf <{hierarchical_name = "top.u_formatted", name = "leaf", node_id = 74 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s55.p <{direction = 0 : i32, hierarchical_name = "top.u_formatted.p", name = "p", node_id = 75 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s56.p <{hierarchical_name = "top.u_formatted.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 76 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s57.pa <{hierarchical_name = "top.pa", is_implicit = false, name = "pa", net_kind = 1 : i32, node_id = 77 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s58.py <{hierarchical_name = "top.py", is_implicit = false, name = "py", net_kind = 1 : i32, node_id = 78 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s59.pp <{hierarchical_name = "top.pp", is_uninstantiated = false, name = "pp", node_id = 79 : i64, referenced_path = "path", referenced_symbol = @s3.path}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "a", formal_ordinal = 0 : i64, formal_path = "top.pp.a", formal_symbol = @s5.$root::@s7.top::@s8.top::@s59.pp::@s60.path::@s61.a, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.pp.a", internal_symbol = @s5.$root::@s7.top::@s8.top::@s59.pp::@s60.path::@s62.a, is_ansi = true, is_net = true, node_id = 80 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "top.pa", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s57.pa, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "y", formal_ordinal = 1 : i64, formal_path = "top.pp.y", formal_symbol = @s5.$root::@s7.top::@s8.top::@s59.pp::@s60.path::@s63.y, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.pp.y", internal_symbol = @s5.$root::@s7.top::@s8.top::@s59.pp::@s60.path::@s64.y, is_ansi = true, is_net = true, node_id = 82 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 83 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "top.py", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s58.py, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
              talos.sv.expression.empty_argument <{node_id = 85 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s60.path <{hierarchical_name = "top.pp", name = "path", node_id = 86 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s61.a <{direction = 0 : i32, hierarchical_name = "top.pp.a", name = "a", node_id = 87 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s62.a <{hierarchical_name = "top.pp.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 88 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.port @s63.y <{direction = 1 : i32, hierarchical_name = "top.pp.y", name = "y", node_id = 89 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s64.y <{hierarchical_name = "top.pp.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 90 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.continuous_assign @s65 <{hierarchical_name = "top.pp", node_id = 91 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 92 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "top.pp.y", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s59.pp::@s60.path::@s64.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "top.pp.a", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s59.pp::@s60.path::@s62.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.symbol.specify_block @s66 <{hierarchical_name = "top.pp", node_id = 95 : i64}> {
              talos.sv.symbol.timing_path @s67 <{hierarchical_name = "top.pp", node_id = 96 : i64}> attributes {talos.simple_timing_path, timing_connection_full = false, timing_delay_count = 1 : i64, timing_delay_fs = array<i64: 1000000>, timing_delay_invariant, timing_edge_identifier = 0 : i32, timing_edge_polarity = 0 : i32, timing_input_count = 1 : i64, timing_input_path = "top.pp.a", timing_input_paths = ["top.pp.a"], timing_input_terminals = [{low = 0 : i64, lsb = 0 : i64, path = "top.pp.a", root_width = 1 : i64, width = 1 : i64}], timing_input_widths = array<i64: 1>, timing_output_count = 1 : i64, timing_output_path = "top.pp.y", timing_output_terminal = {low = 0 : i64, lsb = 0 : i64, path = "top.pp.y", root_width = 1 : i64, width = 1 : i64}, timing_output_width = 1 : i64, timing_polarity = 0 : i32, timing_source_delay_count = 1 : i64, timing_source_terminals, timing_state_dependent = false} {
                talos.sv.expression.named_value <{node_id = 97 : i64, referenced_path = "top.pp.a", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s59.pp::@s60.path::@s62.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 98 : i64, referenced_path = "top.pp.y", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s59.pp::@s60.path::@s64.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 99 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s68.u_pa <{hierarchical_name = "top.u_pa", is_uninstantiated = false, name = "u_pa", node_id = 100 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_pa.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s68.u_pa::@s69.leaf::@s70.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_pa.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s68.u_pa::@s69.leaf::@s71.p, is_ansi = true, is_net = true, node_id = 101 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 508 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "top.pa", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s57.pa, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s69.leaf <{hierarchical_name = "top.u_pa", name = "leaf", node_id = 103 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s70.p <{direction = 0 : i32, hierarchical_name = "top.u_pa.p", name = "p", node_id = 104 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s71.p <{hierarchical_name = "top.u_pa.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 105 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.instance @s72.u_py <{hierarchical_name = "top.u_py", is_uninstantiated = false, name = "u_py", node_id = 106 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_py.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s72.u_py::@s73.leaf::@s74.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_py.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s72.u_py::@s73.leaf::@s75.p, is_ansi = true, is_net = true, node_id = 107 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 509 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 108 : i64, referenced_path = "top.py", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s58.py, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s73.leaf <{hierarchical_name = "top.u_py", name = "leaf", node_id = 109 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s74.p <{direction = 0 : i32, hierarchical_name = "top.u_py.p", name = "p", node_id = 110 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s75.p <{hierarchical_name = "top.u_py.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 111 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s76.cd <{hierarchical_name = "top.cd", is_implicit = false, name = "cd", net_kind = 1 : i32, node_id = 112 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s77.ck <{hierarchical_name = "top.ck", is_implicit = false, name = "ck", net_kind = 1 : i32, node_id = 113 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s78.c <{hierarchical_name = "top.c", is_uninstantiated = false, name = "c", node_id = 114 : i64, referenced_path = "chk", referenced_symbol = @s0.chk}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "d", formal_ordinal = 0 : i64, formal_path = "top.c.d", formal_symbol = @s5.$root::@s7.top::@s8.top::@s78.c::@s79.chk::@s80.d, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.c.d", internal_symbol = @s5.$root::@s7.top::@s8.top::@s78.c::@s79.chk::@s81.d, is_ansi = true, is_net = true, node_id = 115 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 116 : i64, referenced_path = "top.cd", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s76.cd, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "c", formal_ordinal = 1 : i64, formal_path = "top.c.c", formal_symbol = @s5.$root::@s7.top::@s8.top::@s78.c::@s79.chk::@s82.c, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.c.c", internal_symbol = @s5.$root::@s7.top::@s8.top::@s78.c::@s79.chk::@s83.c, is_ansi = true, is_net = true, node_id = 117 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 118 : i64, referenced_path = "top.ck", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s77.ck, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s79.chk <{hierarchical_name = "top.c", name = "chk", node_id = 119 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s80.d <{direction = 0 : i32, hierarchical_name = "top.c.d", name = "d", node_id = 120 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s81.d <{hierarchical_name = "top.c.d", is_implicit = false, name = "d", net_kind = 1 : i32, node_id = 121 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.port @s82.c <{direction = 0 : i32, hierarchical_name = "top.c.c", name = "c", node_id = 122 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s83.c <{hierarchical_name = "top.c.c", is_implicit = false, name = "c", net_kind = 1 : i32, node_id = 123 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.specify_block @s84 <{hierarchical_name = "top.c", node_id = 124 : i64}> {
              talos.sv.symbol.system_timing_check @s85 <{hierarchical_name = "top.c", node_id = 125 : i64}> attributes {simulation.basic_timing_check, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, timing_check_arg_condition_children = array<i64: -1, -1, -1>, timing_check_arg_count = 3 : i64, timing_check_arg_edge_descriptors = [[], [], []], timing_check_arg_edges = [0 : i32, 1 : i32, 0 : i32], timing_check_arg_effective_edges = array<i32: 0, 1, 0>, timing_check_arg_expression_children = array<i64: 0, 1, 2>, timing_check_arg_has_condition = array<i64: 0, 0, 0>, timing_check_arg_has_expression = array<i64: 1, 1, 1>, timing_check_arg_is_time = array<i64: 0, 0, 1>, timing_check_arg_time_fs = array<i64: 0, 0, 1000000>, timing_check_kind = 1 : i32} {
                talos.sv.expression.named_value <{node_id = 126 : i64, referenced_path = "top.c.d", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s78.c::@s79.chk::@s81.d, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 127 : i64, referenced_path = "top.c.c", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s78.c::@s79.chk::@s83.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 128 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s86.u_cd <{hierarchical_name = "top.u_cd", is_uninstantiated = false, name = "u_cd", node_id = 129 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_cd.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s86.u_cd::@s87.leaf::@s88.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_cd.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s86.u_cd::@s87.leaf::@s89.p, is_ansi = true, is_net = true, node_id = 130 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 510 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 131 : i64, referenced_path = "top.cd", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s76.cd, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s87.leaf <{hierarchical_name = "top.u_cd", name = "leaf", node_id = 132 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s88.p <{direction = 0 : i32, hierarchical_name = "top.u_cd.p", name = "p", node_id = 133 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s89.p <{hierarchical_name = "top.u_cd.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 134 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.instance @s90.u_ck <{hierarchical_name = "top.u_ck", is_uninstantiated = false, name = "u_ck", node_id = 135 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_ck.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s90.u_ck::@s91.leaf::@s92.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_ck.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s90.u_ck::@s91.leaf::@s93.p, is_ansi = true, is_net = true, node_id = 136 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 511 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "top.ck", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s77.ck, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s91.leaf <{hierarchical_name = "top.u_ck", name = "leaf", node_id = 138 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s92.p <{direction = 0 : i32, hierarchical_name = "top.u_ck.p", name = "p", node_id = 139 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s93.p <{hierarchical_name = "top.u_ck.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 140 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.variable @s94.variable <{hierarchical_name = "top.variable", lifetime = 1 : i32, name = "variable", node_id = 141 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s95.u_variable <{hierarchical_name = "top.u_variable", is_uninstantiated = false, name = "u_variable", node_id = 142 : i64, referenced_path = "leaf", referenced_symbol = @s1.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_variable.p", formal_symbol = @s5.$root::@s7.top::@s8.top::@s95.u_variable::@s96.leaf::@s97.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_variable.p", internal_symbol = @s5.$root::@s7.top::@s8.top::@s95.u_variable::@s96.leaf::@s98.p, is_ansi = true, is_net = true, node_id = 143 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 144 : i64, referenced_path = "top.variable", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s94.variable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s96.leaf <{hierarchical_name = "top.u_variable", name = "leaf", node_id = 145 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s97.p <{direction = 0 : i32, hierarchical_name = "top.u_variable.p", name = "p", node_id = 146 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s98.p <{hierarchical_name = "top.u_variable.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 147 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.variable @s99.format <{hierarchical_name = "top.format", lifetime = 1 : i32, name = "format", node_id = 148 : i64, semantic_type = !talos.string}> {
        }
        talos.sv.symbol.procedural_block @s100 <{hierarchical_name = "top", node_id = 149 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 150 : i64}> {
            talos.sv.statement.list <{node_id = 151 : i64}> {
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 152 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 153 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 154 : i64, referenced_path = "top.forced", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s18.forced, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 155 : i64, referenced_path = "top.free", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s9.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 156 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 157 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.hierarchical_value <{node_id = 158 : i64, referenced_path = "top.u_inner.l.p", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s24.u_inner::@s25.mid::@s28.l::@s29.leaf::@s31.p, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 159 : i64, referenced_path = "top.free", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s9.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.procedural_deassign <{is_release = true, node_id = 160 : i64}> {
                talos.sv.expression.named_value <{node_id = 161 : i64, referenced_path = "top.released", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s32.released, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 162 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 163 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 164 : i64, referenced_path = "top.variable", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s94.variable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 165 : i64, referenced_path = "top.free", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s9.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 166 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$countdrivers", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 167 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s5.$root::@s7.top::@s8.top}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 168 : i64, referenced_path = "top.counted", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s37.counted, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 169 : i64}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 170 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s5.$root::@s7.top::@s8.top}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "%b", node_id = 171 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.binary_op <{node_id = 172 : i64, operator_kind = 7 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 173 : i64, referenced_path = "top.free", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s9.free, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.named_value <{node_id = 174 : i64, referenced_path = "top.variable", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s94.variable, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 175 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 176 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s5.$root::@s7.top::@s8.top}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "%v", node_id = 177 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 178 : i64, referenced_path = "top.shown", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s42.shown, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 179 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$monitor", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 180 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s5.$root::@s7.top::@s8.top}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 181 : i64, referenced_path = "top.monitored", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s47.monitored, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 182 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 183 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 184 : i64, referenced_path = "top.format", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s99.format, semantic_type = !talos.string}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$sformatf", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 185 : i64, semantic_type = !talos.string, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s5.$root::@s7.top::@s8.top}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 186 : i64, referenced_path = "top.format", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s99.format, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 187 : i64, referenced_path = "top.formatted", referenced_symbol = @s5.$root::@s7.top::@s8.top::@s52.formatted, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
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
}

