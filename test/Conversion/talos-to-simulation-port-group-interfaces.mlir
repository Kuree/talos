// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s

// A net of an interface belongs to the same group under each of its names, also in
// a modport and in a concatenation of a modport expression (IEEE 1800-2023 25.5.4).
// A concatenation connects all of its nets.

// A concatenation keeps the group test independent of whole-net sharing.
// CHECK-DAG: simulation.net.decl [[W:[0-9]+]] {{.*}}hierarchy "top.m.w"
// CHECK-DAG: simulation.net.decl [[A:[0-9]+]] {{.*}}hierarchy "top.two.a"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.m.u_a.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[W]] net = true {{.*}}hierarchy "top.m.u_w.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.m.u_b.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[A]] net = true {{.*}}hierarchy "top.d.u_a.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.d.u_c.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "top.u_pair.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.t.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u_half.p"

module {
  talos.sv.symbol.definition @s0.bus <{definition_kind = 1 : i32, hierarchical_name = "bus", name = "bus", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.direct <{definition_kind = 0 : i32, hierarchical_name = "direct", name = "direct", node_id = 1 : i64}> {
  }
  talos.sv.symbol.definition @s2.leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 2 : i64}> {
  }
  talos.sv.symbol.definition @s3.mid <{definition_kind = 0 : i32, hierarchical_name = "mid", name = "mid", node_id = 3 : i64}> {
  }
  talos.sv.symbol.definition @s4.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
  }
  talos.sv.symbol.definition @s5.two_bits <{definition_kind = 0 : i32, hierarchical_name = "two_bits", name = "two_bits", node_id = 5 : i64}> {
  }
  talos.sv.symbol.root @s6.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 6 : i64}> {
    talos.sv.symbol.compilation_unit @s7 <{hierarchical_name = "$unit", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s8.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 8 : i64, referenced_path = "top", referenced_symbol = @s4.top}> {
      talos.sv.symbol.instance_body @s9.top <{hierarchical_name = "top", name = "top", node_id = 9 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s10.one <{hierarchical_name = "top.one", is_uninstantiated = false, name = "one", node_id = 10 : i64, referenced_path = "bus", referenced_symbol = @s0.bus}> {
          talos.sv.symbol.instance_body @s11.bus <{hierarchical_name = "top.one", name = "bus", node_id = 11 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s6.$root::@s9.top::@s10.one} {
            talos.sv.symbol.net @s12.a <{hierarchical_name = "top.one.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s13.b <{hierarchical_name = "top.one.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s14.c <{hierarchical_name = "top.one.c", is_implicit = false, name = "c", net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.modport @s15.m <{hierarchical_name = "top.one.m", name = "m", node_id = 15 : i64}> {
              talos.sv.symbol.modport_port @s16.a <{hierarchical_name = "top.one.m.a", name = "a", node_id = 16 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {direction = 0 : i32} {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.one.a", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s10.one::@s11.bus::@s12.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.modport_port @s17.x <{hierarchical_name = "top.one.m.x", name = "x", node_id = 18 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {direction = 0 : i32, modport_explicit_connection} {
                talos.sv.expression.concatenation <{node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.one.b", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s10.one::@s11.bus::@s13.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.one.c", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s10.one::@s11.bus::@s14.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s18.two <{hierarchical_name = "top.two", is_uninstantiated = false, name = "two", node_id = 22 : i64, referenced_path = "bus", referenced_symbol = @s0.bus}> {
          talos.sv.symbol.instance_body @s19.bus <{hierarchical_name = "top.two", name = "bus", node_id = 23 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s6.$root::@s9.top::@s10.one} {
            talos.sv.symbol.net @s20.a <{hierarchical_name = "top.two.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 24 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s21.b <{hierarchical_name = "top.two.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 25 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s22.c <{hierarchical_name = "top.two.c", is_implicit = false, name = "c", net_kind = 1 : i32, node_id = 26 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.modport @s23.m <{hierarchical_name = "top.two.m", name = "m", node_id = 27 : i64}> {
              talos.sv.symbol.modport_port @s24.a <{hierarchical_name = "top.two.m.a", name = "a", node_id = 28 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {direction = 0 : i32} {
                talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.two.a", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s18.two::@s19.bus::@s20.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.modport_port @s25.x <{hierarchical_name = "top.two.m.x", name = "x", node_id = 30 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {direction = 0 : i32, modport_explicit_connection} {
                talos.sv.expression.concatenation <{node_id = 31 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.two.b", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s18.two::@s19.bus::@s21.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.two.c", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s18.two::@s19.bus::@s22.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s26.m <{hierarchical_name = "top.m", is_uninstantiated = false, name = "m", node_id = 34 : i64, referenced_path = "mid", referenced_symbol = @s3.mid}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "i", formal_ordinal = 0 : i64, formal_path = "top.m.i", formal_symbol = @s6.$root::@s8.top::@s9.top::@s26.m::@s27.mid::@s28.i, formal_type = !talos.untyped, interface_instance_path = "top.one", interface_instance_symbol = @s6.$root::@s8.top::@s9.top::@s10.one, interface_shape = array<i64>, is_ansi = false, is_net = false, node_id = 35 : i64, provenance = 0 : i32, selected_modport = "m"}> {
          } {
            talos.sv.expression.arbitrary_symbol <{node_id = 36 : i64, referenced_path = "top.one", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s10.one, semantic_type = !talos.virtual_interface<@s6.$root::@s9.top::@s10.one, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s27.mid <{hierarchical_name = "top.m", name = "mid", node_id = 37 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.interface_port @s28.i <{hierarchical_name = "top.m.i", name = "i", node_id = 38 : i64}> {
            }
            talos.sv.symbol.instance @s29.u_a <{hierarchical_name = "top.m.u_a", is_uninstantiated = false, name = "u_a", node_id = 39 : i64, referenced_path = "leaf", referenced_symbol = @s2.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.m.u_a.p", formal_symbol = @s6.$root::@s8.top::@s9.top::@s26.m::@s27.mid::@s29.u_a::@s30.leaf::@s31.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.m.u_a.p", internal_symbol = @s6.$root::@s8.top::@s9.top::@s26.m::@s27.mid::@s29.u_a::@s30.leaf::@s32.p, is_ansi = true, is_net = true, node_id = 40 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
              } {
                talos.sv.expression.hierarchical_value <{node_id = 41 : i64, referenced_path = "top.one.m.a", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s10.one::@s11.bus::@s15.m::@s16.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.instance_body @s30.leaf <{hierarchical_name = "top.m.u_a", name = "leaf", node_id = 42 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s31.p <{direction = 0 : i32, hierarchical_name = "top.m.u_a.p", name = "p", node_id = 43 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.symbol.net @s32.p <{hierarchical_name = "top.m.u_a.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 44 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
                }
              }
            }
            talos.sv.symbol.net @s33.w <{hierarchical_name = "top.m.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 45 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.instance @s34.u_w <{hierarchical_name = "top.m.u_w", is_uninstantiated = false, name = "u_w", node_id = 46 : i64, referenced_path = "leaf", referenced_symbol = @s2.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.m.u_w.p", formal_symbol = @s6.$root::@s8.top::@s9.top::@s26.m::@s27.mid::@s34.u_w::@s35.leaf::@s36.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.m.u_w.p", internal_symbol = @s6.$root::@s8.top::@s9.top::@s26.m::@s27.mid::@s34.u_w::@s35.leaf::@s37.p, is_ansi = true, is_net = true, node_id = 47 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
              } {
                talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.m.w", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s26.m::@s27.mid::@s33.w, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.instance_body @s35.leaf <{hierarchical_name = "top.m.u_w", name = "leaf", node_id = 49 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s36.p <{direction = 0 : i32, hierarchical_name = "top.m.u_w.p", name = "p", node_id = 50 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.symbol.net @s37.p <{hierarchical_name = "top.m.u_w.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 51 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
                }
              }
            }
            talos.sv.symbol.instance @s38.u_b <{hierarchical_name = "top.m.u_b", is_uninstantiated = false, name = "u_b", node_id = 52 : i64, referenced_path = "leaf", referenced_symbol = @s2.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.m.u_b.p", formal_symbol = @s6.$root::@s8.top::@s9.top::@s26.m::@s27.mid::@s38.u_b::@s39.leaf::@s40.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.m.u_b.p", internal_symbol = @s6.$root::@s8.top::@s9.top::@s26.m::@s27.mid::@s38.u_b::@s39.leaf::@s41.p, is_ansi = true, is_net = true, node_id = 53 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
              } {
                talos.sv.expression.element_select <{node_id = 54 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.hierarchical_value <{node_id = 55 : i64, referenced_path = "top.one.m.x", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s10.one::@s11.bus::@s15.m::@s17.x, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 56 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.symbol.instance_body @s39.leaf <{hierarchical_name = "top.m.u_b", name = "leaf", node_id = 57 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s40.p <{direction = 0 : i32, hierarchical_name = "top.m.u_b.p", name = "p", node_id = 58 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.symbol.net @s41.p <{hierarchical_name = "top.m.u_b.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 59 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
                }
              }
            }
            talos.sv.symbol.procedural_block @s42 <{hierarchical_name = "top.m", node_id = 60 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.expression_statement <{node_id = 61 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 62 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.mid", system_scope_path = "top.m", system_scope_symbol = @s6.$root::@s8.top::@s9.top::@s26.m::@s27.mid}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "%v", node_id = 63 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.hierarchical_value <{node_id = 64 : i64, referenced_path = "top.one.m.a", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s10.one::@s11.bus::@s15.m::@s16.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s43.d <{hierarchical_name = "top.d", is_uninstantiated = false, name = "d", node_id = 65 : i64, referenced_path = "direct", referenced_symbol = @s1.direct}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "i", formal_ordinal = 0 : i64, formal_path = "top.d.i", formal_symbol = @s6.$root::@s8.top::@s9.top::@s43.d::@s44.direct::@s45.i, formal_type = !talos.untyped, interface_instance_path = "top.two", interface_instance_symbol = @s6.$root::@s8.top::@s9.top::@s18.two, interface_shape = array<i64>, is_ansi = false, is_net = false, node_id = 66 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.arbitrary_symbol <{node_id = 67 : i64, referenced_path = "top.two", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s18.two, semantic_type = !talos.virtual_interface<@s6.$root::@s9.top::@s10.one, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s44.direct <{hierarchical_name = "top.d", name = "direct", node_id = 68 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.interface_port @s45.i <{hierarchical_name = "top.d.i", name = "i", node_id = 69 : i64}> {
            }
            talos.sv.symbol.instance @s46.u_a <{hierarchical_name = "top.d.u_a", is_uninstantiated = false, name = "u_a", node_id = 70 : i64, referenced_path = "leaf", referenced_symbol = @s2.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.d.u_a.p", formal_symbol = @s6.$root::@s8.top::@s9.top::@s43.d::@s44.direct::@s46.u_a::@s47.leaf::@s48.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.d.u_a.p", internal_symbol = @s6.$root::@s8.top::@s9.top::@s43.d::@s44.direct::@s46.u_a::@s47.leaf::@s49.p, is_ansi = true, is_net = true, node_id = 71 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
              } {
                talos.sv.expression.hierarchical_value <{node_id = 72 : i64, referenced_path = "top.two.a", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s18.two::@s19.bus::@s20.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.instance_body @s47.leaf <{hierarchical_name = "top.d.u_a", name = "leaf", node_id = 73 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s48.p <{direction = 0 : i32, hierarchical_name = "top.d.u_a.p", name = "p", node_id = 74 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.symbol.net @s49.p <{hierarchical_name = "top.d.u_a.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 75 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
                }
              }
            }
            talos.sv.symbol.instance @s50.u_c <{hierarchical_name = "top.d.u_c", is_uninstantiated = false, name = "u_c", node_id = 76 : i64, referenced_path = "leaf", referenced_symbol = @s2.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.d.u_c.p", formal_symbol = @s6.$root::@s8.top::@s9.top::@s43.d::@s44.direct::@s50.u_c::@s51.leaf::@s52.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.d.u_c.p", internal_symbol = @s6.$root::@s8.top::@s9.top::@s43.d::@s44.direct::@s50.u_c::@s51.leaf::@s53.p, is_ansi = true, is_net = true, node_id = 77 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
              } {
                talos.sv.expression.concatenation <{node_id = 500 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.hierarchical_value <{node_id = 78 : i64, referenced_path = "top.two.c", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s18.two::@s19.bus::@s22.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.symbol.instance_body @s51.leaf <{hierarchical_name = "top.d.u_c", name = "leaf", node_id = 79 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s52.p <{direction = 0 : i32, hierarchical_name = "top.d.u_c.p", name = "p", node_id = 80 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.symbol.net @s53.p <{hierarchical_name = "top.d.u_c.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 81 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
                }
              }
            }
            talos.sv.symbol.procedural_block @s54 <{hierarchical_name = "top.d", node_id = 82 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 83 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 84 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.hierarchical_value <{node_id = 85 : i64, referenced_path = "top.two.c", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s18.two::@s19.bus::@s22.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 86 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 87 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 88 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.net @s55.pair <{hierarchical_name = "top.pair", is_implicit = false, name = "pair", net_kind = 1 : i32, node_id = 89 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.net @s56.half <{hierarchical_name = "top.half", is_implicit = false, name = "half", net_kind = 1 : i32, node_id = 90 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s57.u_pair <{hierarchical_name = "top.u_pair", is_uninstantiated = false, name = "u_pair", node_id = 91 : i64, referenced_path = "leaf", referenced_symbol = @s2.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_pair.p", formal_symbol = @s6.$root::@s8.top::@s9.top::@s57.u_pair::@s58.leaf::@s59.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_pair.p", internal_symbol = @s6.$root::@s8.top::@s9.top::@s57.u_pair::@s58.leaf::@s60.p, is_ansi = true, is_net = true, node_id = 92 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.element_select <{node_id = 93 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "top.pair", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s55.pair, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 95 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.instance_body @s58.leaf <{hierarchical_name = "top.u_pair", name = "leaf", node_id = 96 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s59.p <{direction = 0 : i32, hierarchical_name = "top.u_pair.p", name = "p", node_id = 97 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s60.p <{hierarchical_name = "top.u_pair.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 98 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.instance @s61.t <{hierarchical_name = "top.t", is_uninstantiated = false, name = "t", node_id = 99 : i64, referenced_path = "two_bits", referenced_symbol = @s5.two_bits}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.t.p", formal_symbol = @s6.$root::@s8.top::@s9.top::@s61.t::@s62.two_bits::@s63.p, formal_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, internal_path = "top.t.p", internal_symbol = @s6.$root::@s8.top::@s9.top::@s61.t::@s62.two_bits::@s64.p, is_ansi = true, is_net = true, node_id = 100 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 101 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "top.half", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s56.half, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
              talos.sv.expression.hierarchical_value <{node_id = 103 : i64, referenced_path = "top.one.b", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s10.one::@s11.bus::@s13.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s62.two_bits <{hierarchical_name = "top.t", name = "two_bits", node_id = 104 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s63.p <{direction = 0 : i32, hierarchical_name = "top.t.p", name = "p", node_id = 105 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s64.p <{hierarchical_name = "top.t.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 106 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.instance @s65.u_half <{hierarchical_name = "top.u_half", is_uninstantiated = false, name = "u_half", node_id = 107 : i64, referenced_path = "leaf", referenced_symbol = @s2.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.u_half.p", formal_symbol = @s6.$root::@s8.top::@s9.top::@s65.u_half::@s66.leaf::@s67.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u_half.p", internal_symbol = @s6.$root::@s8.top::@s9.top::@s65.u_half::@s66.leaf::@s68.p, is_ansi = true, is_net = true, node_id = 108 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.concatenation <{node_id = 501 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 109 : i64, referenced_path = "top.half", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s56.half, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s66.leaf <{hierarchical_name = "top.u_half", name = "leaf", node_id = 110 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s67.p <{direction = 0 : i32, hierarchical_name = "top.u_half.p", name = "p", node_id = 111 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s68.p <{hierarchical_name = "top.u_half.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 112 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.primitive_instance @s69 <{hierarchical_name = "top", node_id = 113 : i64}> attributes {primitive_name = "pullup", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 114 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.half", referenced_symbol = @s6.$root::@s8.top::@s9.top::@s56.half, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.empty_argument <{node_id = 116 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}

