// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// The delays, reject limits and error limits of SDF are final: no percentage and
// no PATHPULSE$ changes them (IEEE 1800-2023 30.7.3). An input port of 144 bits
// with an interconnect delay is a path without inputs (32.4.4). The call during
// the simulation gets the numbers of these rules for its objects.

// CHECK: simulation.timing_path.procedural.register {{.*}}inputs() {{.*}}delays = array<i64: 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32>, {{.*}}output_width = 144 : i64, pulse_error = array<i64: 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22>, pulse_reject = array<i64: 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1>
// CHECK-COUNT-2: simulation.timing_path.procedural.register {{.*}}delays = array<i64: 3, 4, 3, 3, 4, 4, 3, 3, 4, 4, 4, 3>, {{.*}}pulse_error = array<i64: 2, 4, 2, 2, 4, 4, 2, 2, 4, 4, 4, 2>, pulse_reject = array<i64: 1, 2, 1, 1, 2, 2, 1, 1, 2, 2, 2, 1>
// CHECK-NOT: procedural.register
// CHECK: simulation.file.sdf_annotate {{.*}}<{call = 0 : i32, table = "2 1000000 100 100 3 3:top3:top1000000 1000000 5:top.u4:leaf1000000 1000000 5:top.l4:load1000000 1000000 2 1 1:a0:1:y0:0 0 0:0 0 0 0 0 1 1 1 1:b0:1:y0:0 0 0:0 0 0 0 0 1 2 0 {{.*}}2 1:i0 1 1 1 0 0 0 0 0 1 0 0 1 0 1 1 0:1 1 3 0 0 0 0 "}>
// CHECK-NOT: sdf_

module {
  talos.sv.symbol.definition @s0.leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.load <{definition_kind = 0 : i32, hierarchical_name = "load", name = "load", node_id = 1 : i64}> {
  }
  talos.sv.symbol.definition @s2.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 2 : i64}> {
  }
  talos.sv.symbol.root @s3.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> attributes {sdf_table = "2 1 100 100 3 3:top3:top1000000 1000000 5:top.u4:leaf1000000 1000000 5:top.l4:load1000000 1000000 2 1 1:a0:1:y0:0 0 0:0 0 0 0 0 0 1 1:b0:1:y0:0 0 0:0 0 0 0 0 0 0 4 1 1:a0 1 1 0 0 0 0 0 0 0 1 1:b0 1 1 0 0 0 0 0 0 0 1 1:y1 1 0 0 0 0 0 0 0 0 2 1:i0 1 1 1 0 0 0 0 0 0 0 1 0 1 1 0:1 1 3 0 0 0 0 "} {
    talos.sv.symbol.compilation_unit @s4 <{hierarchical_name = "$unit", node_id = 4 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s2.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {simulation.vpi_definition_name = "top", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s7.a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s8.b <{hierarchical_name = "top.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s9.y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s10.w <{hierarchical_name = "top.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.instance @s11.u <{hierarchical_name = "top.u", is_uninstantiated = false, name = "u", node_id = 11 : i64, referenced_path = "leaf", referenced_symbol = @s0.leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "a", formal_ordinal = 0 : i64, formal_path = "top.u.a", formal_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s13.a, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u.a", internal_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s14.a, is_ansi = true, is_net = true, node_id = 12 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 0 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.a", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "b", formal_ordinal = 1 : i64, formal_path = "top.u.b", formal_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s15.b, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u.b", internal_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s16.b, is_ansi = true, is_net = true, node_id = 14 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 1 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.b", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s8.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "y", formal_ordinal = 2 : i64, formal_path = "top.u.y", formal_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s17.y, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.u.y", internal_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s18.y, is_ansi = true, is_net = true, node_id = 16 : i64, provenance = 0 : i32}> attributes {sdf_row = 2 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.y", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s9.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
              talos.sv.expression.empty_argument <{node_id = 19 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
            }
          }
          talos.sv.symbol.instance_body @s12.leaf <{hierarchical_name = "top.u", name = "leaf", node_id = 20 : i64}> attributes {simulation.vpi_definition_name = "leaf", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s13.a <{direction = 0 : i32, hierarchical_name = "top.u.a", name = "a", node_id = 21 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s14.a <{hierarchical_name = "top.u.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 22 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.port @s15.b <{direction = 0 : i32, hierarchical_name = "top.u.b", name = "b", node_id = 23 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s16.b <{hierarchical_name = "top.u.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 24 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.port @s17.y <{direction = 1 : i32, hierarchical_name = "top.u.y", name = "y", node_id = 25 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s18.y <{hierarchical_name = "top.u.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 26 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.symbol.continuous_assign @s19 <{hierarchical_name = "top.u", node_id = 27 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.u.y", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s18.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.binary_op <{node_id = 30 : i64, operator_kind = 5 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.u.a", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s14.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                  talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.u.b", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s16.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
            }
            talos.sv.symbol.specify_block @s20 <{hierarchical_name = "top.u", node_id = 33 : i64}> {
              talos.sv.symbol.timing_path @s21 <{hierarchical_name = "top.u", node_id = 34 : i64}> attributes {sdf_row = 0 : i32, talos.simple_timing_path, timing_connection_full = true, timing_delay_count = 2 : i64, timing_delay_fs = array<i64: 3000000, 4000000>, timing_error_fs = array<i64: 2000000, 4000000>, timing_reject_fs = array<i64: 1000000, 2000000>, timing_edge_identifier = 0 : i32, timing_edge_polarity = 0 : i32, timing_input_count = 2 : i64, timing_input_paths = ["top.u.a", "top.u.b"], timing_input_terminals = [{low = 0 : i64, lsb = 0 : i64, path = "top.u.a", root_width = 1 : i64, width = 1 : i64}, {low = 0 : i64, lsb = 0 : i64, path = "top.u.b", root_width = 1 : i64, width = 1 : i64}], timing_input_widths = array<i64: 1, 1>, timing_output_count = 1 : i64, timing_output_path = "top.u.y", timing_output_terminal = {low = 0 : i64, lsb = 0 : i64, path = "top.u.y", root_width = 1 : i64, width = 1 : i64}, timing_output_width = 1 : i64, timing_polarity = 0 : i32, timing_source_delay_count = 1 : i64, timing_source_terminals, timing_state_dependent = false} {
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.u.a", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s14.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.u.b", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s16.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.u.y", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s11.u::@s12.leaf::@s18.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s22.l <{hierarchical_name = "top.l", is_uninstantiated = false, name = "l", node_id = 39 : i64, referenced_path = "load", referenced_symbol = @s1.load}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "i", formal_ordinal = 0 : i64, formal_path = "top.l.i", formal_symbol = @s3.$root::@s5.top::@s6.top::@s22.l::@s23.load::@s24.i, formal_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, internal_path = "top.l.i", internal_symbol = @s3.$root::@s5.top::@s6.top::@s22.l::@s23.load::@s25.i, is_ansi = true, is_net = true, node_id = 40 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = array<i64: 21000000, 22000000, 23000000, 24000000, 25000000, 26000000, 27000000, 28000000, 29000000, 30000000, 31000000, 32000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 11000000, 12000000, 13000000, 14000000, 15000000, 16000000, 17000000, 18000000, 19000000, 20000000, 21000000, 22000000>, sdf_row = 3 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.w", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s10.w, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
          }
          talos.sv.symbol.instance_body @s23.load <{hierarchical_name = "top.l", name = "load", node_id = 42 : i64}> attributes {simulation.vpi_definition_name = "load", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s24.i <{direction = 0 : i32, hierarchical_name = "top.l.i", name = "i", node_id = 43 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s25.i <{hierarchical_name = "top.l.i", is_implicit = false, name = "i", net_kind = 1 : i32, node_id = 44 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s27 <{hierarchical_name = "top", node_id = 49 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 50 : i64}> {
            talos.sv.timing.delay <{node_id = 51 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 52 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 53 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sdf_annotate", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 54 : i64, sdf_runtime = {call = 0 : i32, log = ""}, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s3.$root::@s5.top::@s6.top}> {
                talos.sv.expression.string_literal <{constant_value = "bank.sdf", node_id = 55 : i64, semantic_type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}
