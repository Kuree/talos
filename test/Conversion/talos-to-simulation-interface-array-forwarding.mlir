// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s
// RUN: talos-opt %s '--test-talos-edit-attributes=op=talos.sv.port.connection replace-from=\"host\" replace-to=\"\"' --talos-sim-prepare | FileCheck %s
// RUN: not talos-opt %s '--test-talos-edit-attributes=match={array_range = array<i64: 0, 2>} set={array_range = array<i64: 0, 3>}' --talos-sim-prepare 2>&1 | FileCheck %s --check-prefix=INVALID
// Forwarding a received interface array introduces a detached symbol stub.
// It must not acquire a duplicate VPI array identity or fail extent checks.
// CHECK: simulation.design
// CHECK: simulation.vpi_object.anchor {{.*}} hierarchy "top.rif" debug "rif"
// CHECK-NOT: simulation.vpi_object.anchor {{.*}} hierarchy "rif"
// INVALID: instance-array dimension has 3 elements but its source range requires 4

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.adapter <{definition_kind = 0 : i32, hierarchical_name = "adapter", name = "adapter", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.inner <{definition_kind = 0 : i32, hierarchical_name = "inner", name = "inner", node_id = 1 : i64}> {
  }
  talos.sv.symbol.definition @s2.simple_if <{definition_kind = 1 : i32, hierarchical_name = "simple_if", name = "simple_if", node_id = 2 : i64}> {
  }
  talos.sv.symbol.definition @s3.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
  }
  talos.sv.symbol.root @s4.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 4 : i64}> {
    talos.sv.symbol.compilation_unit @s5 <{hierarchical_name = "$unit", node_id = 5 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
    }
    talos.sv.symbol.instance @s6.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 6 : i64, referenced_path = "top", referenced_symbol = @s3.top}> {
      talos.sv.symbol.instance_body @s7.top <{hierarchical_name = "top", name = "top", node_id = 7 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.instance_array @s8.rif <{array_range = array<i64: 0, 2>, hierarchical_name = "top.rif", name = "rif", node_id = 8 : i64}> {
          talos.sv.symbol.instance @s9 <{hierarchical_name = "top.rif[0]", is_uninstantiated = false, node_id = 9 : i64, referenced_path = "simple_if", referenced_symbol = @s2.simple_if}> {
            talos.sv.symbol.instance_body @s10.simple_if <{hierarchical_name = "top.rif[0]", name = "simple_if", node_id = 10 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "simple_if", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s4.$root::@s7.top::@s8.rif::@s9, vpi_scope_kind = 601 : i32} {
              talos.sv.symbol.variable @s11.v <{hierarchical_name = "top.rif[0].v", lifetime = 1 : i32, name = "v", node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
              talos.sv.symbol.modport @s12.host <{hierarchical_name = "top.rif[0].host", name = "host", node_id = 12 : i64}> {
                talos.sv.symbol.modport_port @s13.v <{hierarchical_name = "top.rif[0].host.v", name = "v", node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {direction = 0 : i32} {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.rif[0].v", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.rif::@s9::@s10.simple_if::@s11.v, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
          talos.sv.symbol.instance @s14 <{hierarchical_name = "top.rif[1]", is_uninstantiated = false, node_id = 15 : i64, referenced_path = "simple_if", referenced_symbol = @s2.simple_if}> {
            talos.sv.symbol.instance_body @s15.simple_if <{hierarchical_name = "top.rif[1]", name = "simple_if", node_id = 16 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "simple_if", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s4.$root::@s7.top::@s8.rif::@s9, vpi_scope_kind = 601 : i32} {
              talos.sv.symbol.variable @s16.v <{hierarchical_name = "top.rif[1].v", lifetime = 1 : i32, name = "v", node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
              talos.sv.symbol.modport @s17.host <{hierarchical_name = "top.rif[1].host", name = "host", node_id = 18 : i64}> {
                talos.sv.symbol.modport_port @s18.v <{hierarchical_name = "top.rif[1].host.v", name = "v", node_id = 19 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {direction = 0 : i32} {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.rif[1].v", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.rif::@s14::@s15.simple_if::@s16.v, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
          talos.sv.symbol.instance @s19 <{hierarchical_name = "top.rif[2]", is_uninstantiated = false, node_id = 21 : i64, referenced_path = "simple_if", referenced_symbol = @s2.simple_if}> {
            talos.sv.symbol.instance_body @s20.simple_if <{hierarchical_name = "top.rif[2]", name = "simple_if", node_id = 22 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "simple_if", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s4.$root::@s7.top::@s8.rif::@s9, vpi_scope_kind = 601 : i32} {
              talos.sv.symbol.variable @s21.v <{hierarchical_name = "top.rif[2].v", lifetime = 1 : i32, name = "v", node_id = 23 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
              talos.sv.symbol.modport @s22.host <{hierarchical_name = "top.rif[2].host", name = "host", node_id = 24 : i64}> {
                talos.sv.symbol.modport_port @s23.v <{hierarchical_name = "top.rif[2].host.v", name = "v", node_id = 25 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {direction = 0 : i32} {
                  talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.rif[2].v", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.rif::@s19::@s20.simple_if::@s21.v, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s24.u_ad <{hierarchical_name = "top.u_ad", is_uninstantiated = false, name = "u_ad", node_id = 27 : i64, referenced_path = "adapter", referenced_symbol = @s0.adapter}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "rif", formal_ordinal = 0 : i64, formal_path = "top.u_ad.rif", formal_symbol = @s4.$root::@s6.top::@s7.top::@s24.u_ad::@s25.adapter::@s27.rif, formal_type = !talos.untyped, interface_instance_path = "top.rif", interface_instance_symbol = @s4.$root::@s6.top::@s7.top::@s8.rif, interface_shape = array<i64: 0, 2>, is_ansi = false, is_net = false, node_id = 28 : i64, provenance = 1 : i32, selected_modport = "host"}> {
          } {
            talos.sv.expression.arbitrary_symbol <{node_id = 29 : i64, referenced_path = "top.rif", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.rif, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.virtual_interface<@s4.$root::@s7.top::@s8.rif::@s9, "">>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s25.adapter <{hierarchical_name = "top.u_ad", name = "adapter", node_id = 30 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "adapter", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
            talos.sv.symbol.parameter @s26.N <{constant_value = "3", hierarchical_name = "top.u_ad.N", name = "N", node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
            talos.sv.symbol.interface_port @s27.rif <{hierarchical_name = "top.u_ad.rif", name = "rif", node_id = 33 : i64}> {
            }
            talos.sv.symbol.instance @s28.u_inner <{hierarchical_name = "top.u_ad.u_inner", is_uninstantiated = false, name = "u_inner", node_id = 34 : i64, referenced_path = "inner", referenced_symbol = @s1.inner}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "rif", formal_ordinal = 0 : i64, formal_path = "top.u_ad.u_inner.rif", formal_symbol = @s4.$root::@s6.top::@s7.top::@s24.u_ad::@s25.adapter::@s28.u_inner::@s29.inner::@s31.rif, formal_type = !talos.untyped, interface_instance_path = "rif", interface_instance_symbol = @s35.rif, interface_shape = array<i64: 0, 2>, is_ansi = false, is_net = false, node_id = 35 : i64, provenance = 1 : i32, selected_modport = "host"}> {
              } {
                talos.sv.expression.arbitrary_symbol <{node_id = 36 : i64, referenced_path = "rif", referenced_symbol = @s35.rif, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.virtual_interface<@s4.$root::@s7.top::@s8.rif::@s9, "host">>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.instance_body @s29.inner <{hierarchical_name = "top.u_ad.u_inner", name = "inner", node_id = 37 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "inner", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
                talos.sv.symbol.parameter @s30.N <{constant_value = "3", hierarchical_name = "top.u_ad.u_inner.N", name = "N", node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.u_ad.N", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s24.u_ad::@s25.adapter::@s26.N, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {folded_constant = "3", is_signed = true} {
                  }
                }
                talos.sv.symbol.interface_port @s31.rif <{hierarchical_name = "top.u_ad.u_inner.rif", name = "rif", node_id = 40 : i64}> {
                }
                talos.sv.symbol.variable @s32.got <{hierarchical_name = "top.u_ad.u_inner.got", lifetime = 1 : i32, name = "got", node_id = 41 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.symbol.continuous_assign @s33 <{hierarchical_name = "top.u_ad.u_inner", node_id = 42 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.u_ad.u_inner.got", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s24.u_ad::@s25.adapter::@s28.u_inner::@s29.inner::@s32.got, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.hierarchical_value <{node_id = 45 : i64, referenced_path = "top.rif[0].host.v", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.rif::@s9::@s10.simple_if::@s12.host::@s13.v, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s34 <{hierarchical_name = "top", node_id = 46 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 47 : i64}> {
            talos.sv.timing.delay <{node_id = 48 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 49 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 51 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s4.$root::@s6.top::@s7.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "%b", node_id = 52 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.hierarchical_value <{node_id = 53 : i64, referenced_path = "top.rif[0].v", referenced_symbol = @s4.$root::@s6.top::@s7.top::@s8.rif::@s9::@s10.simple_if::@s11.v, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
  talos.sv.symbol.instance_array @s35.rif <{array_range = array<i64: 0, 2>, hierarchical_name = "rif", name = "rif", node_id = 54 : i64}> {
  }
}
