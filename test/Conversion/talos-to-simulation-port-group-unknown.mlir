// RUN: talos-opt %s --split-input-file --talos-sim-prepare=optimize-input-nets=true | FileCheck %s --implicit-check-not='net = false'

// Every port stays a net where the nets of a use are not known: $dumpvars covers
// the hierarchy, and a string with %v can become a format later (IEEE 1800-2023
// 21.2.1.4, 21.7.1.2). Without the ports that a call of $sdf_annotate delays,
// each port is a net of its own (32.4.4).

// CHECK: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "dump.u.p"
// CHECK: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "string.u.p"
// CHECK-DAG: simulation.net.decl {{.*}}hierarchy "sdf.u_free.p"
// CHECK-DAG: simulation.net.decl {{.*}}hierarchy "sdf.u_free.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "sdf.u_free.p"

module {
  talos.sv.symbol.definition @s0.leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "dump", name = "dump", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "dump", is_uninstantiated = false, name = "dump", node_id = 4 : i64, referenced_path = "dump", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "dump", name = "dump", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s6.a <{hierarchical_name = "dump.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s7.u <{hierarchical_name = "dump.u", is_uninstantiated = false, name = "u", node_id = 7 : i64, referenced_path = "leaf", referenced_symbol = @s0.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "dump.u.p", formal_symbol = @s2.$root::@s4.top::@s5.top::@s7.u::@s8.leaf::@s9.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "dump.u.p", internal_symbol = @s2.$root::@s4.top::@s5.top::@s7.u::@s8.leaf::@s10.p, is_ansi = true, is_net = true, node_id = 8 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "dump.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s8.leaf <{hierarchical_name = "dump.u", name = "leaf", node_id = 10 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s9.p <{direction = 0 : i32, hierarchical_name = "dump.u.p", name = "p", node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s10.p <{hierarchical_name = "dump.u.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "dump", node_id = 13 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$dumpvars", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 15 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "dump", system_scope_symbol = @s2.$root::@s4.top::@s5.top}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}


// -----

module {
  talos.sv.symbol.definition @s0.leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "string", name = "string", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "string", is_uninstantiated = false, name = "string", node_id = 4 : i64, referenced_path = "string", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "string", name = "string", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s6.a <{hierarchical_name = "string.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s7.u <{hierarchical_name = "string.u", is_uninstantiated = false, name = "u", node_id = 7 : i64, referenced_path = "leaf", referenced_symbol = @s0.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "string.u.p", formal_symbol = @s2.$root::@s4.top::@s5.top::@s7.u::@s8.leaf::@s9.p, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "string.u.p", internal_symbol = @s2.$root::@s4.top::@s5.top::@s7.u::@s8.leaf::@s10.p, is_ansi = true, is_net = true, node_id = 8 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "string.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s8.leaf <{hierarchical_name = "string.u", name = "leaf", node_id = 10 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s9.p <{direction = 0 : i32, hierarchical_name = "string.u.p", name = "p", node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s10.p <{hierarchical_name = "string.u.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.variable @s11.format <{hierarchical_name = "string.format", lifetime = 1 : i32, name = "format", node_id = 13 : i64, semantic_type = !talos.string}> {
          talos.sv.expression.conversion <{node_id = 14 : i64, semantic_type = !talos.string}> attributes {is_implicit = true, is_signed = false} {
            talos.sv.expression.string_literal <{constant_value = "%v", node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}


// -----

module {
  talos.sv.symbol.definition @s0.leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.mid <{definition_kind = 0 : i32, hierarchical_name = "mid", name = "mid", node_id = 1 : i64}> {
  }
  talos.sv.symbol.definition @s2.path <{definition_kind = 0 : i32, hierarchical_name = "path", name = "path", node_id = 2 : i64}> {
  }
  talos.sv.symbol.definition @s3.top <{definition_kind = 0 : i32, hierarchical_name = "sdf", name = "sdf", node_id = 3 : i64}> {
  }
  talos.sv.symbol.root @s4.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 4 : i64}> attributes {sdf_table = "2 1 100 100 6 3:top3:top1000000 1000000 10:sdf.u_free3:mid1000000 1000000 12:sdf.u_free.l4:leaf1000000 1000000 10:sdf.u_late3:mid1000000 1000000 12:sdf.u_late.l4:leaf1000000 1000000 10:sdf.u_path4:path1000000 1000000 0 0 6 1 1:p0 1 1 0 0 0 0 0 0 0 2 1:p0 1 1 0 0 0 0 0 0 0 3 1:p0 1 1 1 1 0 0 0 16777215 0 4 1:p0 1 1 0 0 0 0 0 0 0 5 1:a0 1 1 0 0 0 0 0 0 0 5 1:y1 1 0 0 0 0 0 0 0 0 1 2 4294967295 13:free.sdf:2:530 0 0 0 0 "} {
    talos.sv.symbol.compilation_unit @s5 <{hierarchical_name = "$unit", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s6.top <{hierarchical_name = "sdf", is_uninstantiated = false, name = "sdf", node_id = 6 : i64, referenced_path = "sdf", referenced_symbol = @s3.top}> {
      talos.sv.symbol.instance_body @s7.top <{hierarchical_name = "sdf", name = "sdf", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s8.free <{hierarchical_name = "sdf.free", is_implicit = false, name = "free", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.instance @s9.u_free <{hierarchical_name = "sdf.u_free", is_uninstantiated = false, name = "u_free", node_id = 9 : i64, referenced_path = "mid", referenced_symbol = @s1.mid}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "sdf.u_free.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s9.u_free::@s10.mid::@s11.p, formal_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, internal_path = "sdf.u_free.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s9.u_free::@s10.mid::@s12.p, is_ansi = true, is_net = true, node_id = 10 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 0 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "sdf.free", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.free, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s10.mid <{hierarchical_name = "sdf.u_free", name = "mid", node_id = 12 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s11.p <{direction = 0 : i32, hierarchical_name = "sdf.u_free.p", name = "p", node_id = 13 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s12.p <{hierarchical_name = "sdf.u_free.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.instance @s13.l <{hierarchical_name = "sdf.u_free.l", is_uninstantiated = false, name = "l", node_id = 15 : i64, referenced_path = "leaf", referenced_symbol = @s0.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "sdf.u_free.l.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s9.u_free::@s10.mid::@s13.l::@s14.leaf::@s15.p, formal_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, internal_path = "sdf.u_free.l.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s9.u_free::@s10.mid::@s13.l::@s14.leaf::@s16.p, is_ansi = true, is_net = true, node_id = 16 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 1 : i32} {
              } {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "sdf.u_free.p", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s9.u_free::@s10.mid::@s12.p, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.instance_body @s14.leaf <{hierarchical_name = "sdf.u_free.l", name = "leaf", node_id = 18 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s15.p <{direction = 0 : i32, hierarchical_name = "sdf.u_free.l.p", name = "p", node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                }
                talos.sv.symbol.net @s16.p <{hierarchical_name = "sdf.u_free.l.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {inferred_input_net} {
                }
              }
            }
          }
        }
        talos.sv.symbol.net @s17.late <{hierarchical_name = "sdf.late", is_implicit = false, name = "late", net_kind = 1 : i32, node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.instance @s18.u_late <{hierarchical_name = "sdf.u_late", is_uninstantiated = false, name = "u_late", node_id = 22 : i64, referenced_path = "mid", referenced_symbol = @s1.mid}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "sdf.u_late.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s18.u_late::@s19.mid::@s20.p, formal_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, internal_path = "sdf.u_late.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s18.u_late::@s19.mid::@s21.p, is_ansi = true, is_net = true, node_id = 23 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 2 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "sdf.late", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s17.late, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s19.mid <{hierarchical_name = "sdf.u_late", name = "mid", node_id = 25 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s20.p <{direction = 0 : i32, hierarchical_name = "sdf.u_late.p", name = "p", node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s21.p <{hierarchical_name = "sdf.u_late.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 27 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.instance @s22.l <{hierarchical_name = "sdf.u_late.l", is_uninstantiated = false, name = "l", node_id = 28 : i64, referenced_path = "leaf", referenced_symbol = @s0.leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "sdf.u_late.l.p", formal_symbol = @s4.$root::@s6.top::@s7.top::@s18.u_late::@s19.mid::@s22.l::@s23.leaf::@s24.p, formal_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, internal_path = "sdf.u_late.l.p", internal_symbol = @s4.$root::@s6.top::@s7.top::@s18.u_late::@s19.mid::@s22.l::@s23.leaf::@s25.p, is_ansi = true, is_net = true, node_id = 29 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 3 : i32} {
              } {
                talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "sdf.u_late.p", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s18.u_late::@s19.mid::@s21.p, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.instance_body @s23.leaf <{hierarchical_name = "sdf.u_late.l", name = "leaf", node_id = 31 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.symbol.port @s24.p <{direction = 0 : i32, hierarchical_name = "sdf.u_late.l.p", name = "p", node_id = 32 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                }
                talos.sv.symbol.net @s25.p <{hierarchical_name = "sdf.u_late.l.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 33 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {inferred_input_net} {
                }
              }
            }
          }
        }
        talos.sv.symbol.net @s26.pa <{hierarchical_name = "sdf.pa", is_implicit = false, name = "pa", net_kind = 1 : i32, node_id = 34 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s27.py <{hierarchical_name = "sdf.py", is_implicit = false, name = "py", net_kind = 1 : i32, node_id = 35 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s28.u_path <{hierarchical_name = "sdf.u_path", is_uninstantiated = false, name = "u_path", node_id = 36 : i64, referenced_path = "path", referenced_symbol = @s2.path}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "a", formal_ordinal = 0 : i64, formal_path = "sdf.u_path.a", formal_symbol = @s4.$root::@s6.top::@s7.top::@s28.u_path::@s29.path::@s30.a, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "sdf.u_path.a", internal_symbol = @s4.$root::@s6.top::@s7.top::@s28.u_path::@s29.path::@s31.a, is_ansi = true, is_net = true, node_id = 37 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 4 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "sdf.pa", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s26.pa, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "y", formal_ordinal = 1 : i64, formal_path = "sdf.u_path.y", formal_symbol = @s4.$root::@s6.top::@s7.top::@s28.u_path::@s29.path::@s32.y, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "sdf.u_path.y", internal_symbol = @s4.$root::@s6.top::@s7.top::@s28.u_path::@s29.path::@s33.y, is_ansi = true, is_net = true, node_id = 39 : i64, provenance = 0 : i32}> attributes {sdf_row = 5 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 40 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "sdf.py", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s27.py, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
              talos.sv.expression.empty_argument <{node_id = 42 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s29.path <{hierarchical_name = "sdf.u_path", name = "path", node_id = 43 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s30.a <{direction = 0 : i32, hierarchical_name = "sdf.u_path.a", name = "a", node_id = 44 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s31.a <{hierarchical_name = "sdf.u_path.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 45 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.port @s32.y <{direction = 1 : i32, hierarchical_name = "sdf.u_path.y", name = "y", node_id = 46 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s33.y <{hierarchical_name = "sdf.u_path.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 47 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.continuous_assign @s34 <{hierarchical_name = "sdf.u_path", node_id = 48 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "sdf.u_path.y", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s28.u_path::@s29.path::@s33.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "sdf.u_path.a", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s28.u_path::@s29.path::@s31.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.symbol.specify_block @s35 <{hierarchical_name = "sdf.u_path", node_id = 52 : i64}> {
              talos.sv.symbol.timing_path @s36 <{hierarchical_name = "sdf.u_path", node_id = 53 : i64}> attributes {sdf_row = 0 : i32, talos.simple_timing_path, timing_connection_full = false, timing_delay_count = 1 : i64, timing_delay_fs = array<i64: 1000000>, timing_delay_invariant, timing_edge_identifier = 0 : i32, timing_edge_polarity = 0 : i32, timing_input_count = 1 : i64, timing_input_path = "sdf.u_path.a", timing_input_paths = ["sdf.u_path.a"], timing_input_terminals = [{low = 0 : i64, lsb = 0 : i64, path = "sdf.u_path.a", root_width = 1 : i64, width = 1 : i64}], timing_input_widths = array<i64: 1>, timing_output_count = 1 : i64, timing_output_path = "sdf.u_path.y", timing_output_terminal = {low = 0 : i64, lsb = 0 : i64, path = "sdf.u_path.y", root_width = 1 : i64, width = 1 : i64}, timing_output_width = 1 : i64, timing_polarity = 0 : i32, timing_source_delay_count = 1 : i64, timing_source_terminals, timing_state_dependent = false} {
                talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "sdf.u_path.a", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s28.u_path::@s29.path::@s31.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "sdf.u_path.y", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s28.u_path::@s29.path::@s33.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 56 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s37 <{hierarchical_name = "sdf", node_id = 57 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 58 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sdf_annotate", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 59 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "sdf", system_scope_symbol = @s4.$root::@s6.top::@s7.top}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "free.sdf", node_id = 60 : i64, semantic_type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

