// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// interface I;
//   logic [3:0] a, d;
//   modport rw(input .p({a, d}), output .o({a, d}));
// endinterface
// module top;
//   I i0(), i1();
//   virtual I.rw vifs[2] = '{i0, i1};
//   int idx = 0, calls = 0, ccalls = 0;
//   logic [7:0] r;
//   logic [1:0] c;
//   function automatic int f(); calls++; return idx; endfunction
//   function automatic int fc(); ccalls++; return idx; endfunction
//   always_comb c = vifs[fc()].p[1:0];
//   initial begin
//     r = vifs[f()].p;
//     vifs[f()].o = 8'h35;
//     vifs[f()].o <= 8'h46;
//     vifs[f()].o += 8'h11;
//   end
// endmodule
//
// IEEE 1800-2023 9.2.2.2.1, 11.3.5, 11.5.3, 25.5.4: a virtual-interface index
// with side effects is evaluated once per modport expression in always_comb,
// reads, blocking, nonblocking, and compound writes, while always_comb still
// waits only for the selected bits, the handle array, and the index input.

// CHECK-LABEL: simulation.func private @unit_6(
// CHECK-SAME: %arg0: !simulation.context
// CHECK-SAME: %[[VIFS:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_array<0 : 1 x !simulation.virtual_interface<
// CHECK-SAME: %[[IDX:arg[0-9]+]]: !simulation.ref<i32>
// CHECK-NOT: simulation.context.storage %arg0[0]
// CHECK-NOT: simulation.context.storage %arg0[2]
// CHECK: simulation.call @unit_5(%arg0)
// CHECK-NOT: simulation.call @unit_5(
// CHECK: %[[D0_LO:.+]] = simulation.ref.extract %{{.+}} from 0 : !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>> -> !simulation.ref<!simulation.logic<2>>
// CHECK: %[[D1_LO:.+]] = simulation.ref.extract %{{.+}} from 0 : !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>> -> !simulation.ref<!simulation.logic<2>>
// CHECK: simulation.suspend.any %[[VIFS]], %[[IDX]], %[[D0_LO]], %[[D1_LO]], {{.*}} edges [0, 0, 0, 0] to

// CHECK-LABEL: simulation.func private @unit_7(
// CHECK: simulation.call @unit_4(%arg0)
// CHECK: simulation.ref.store %{{.+}} to %arg2
// CHECK: simulation.call @unit_4(%arg0)
// CHECK: simulation.ref.store
// CHECK: simulation.ref.store
// CHECK: simulation.call @unit_4(%arg0)
// CHECK: simulation.nba.enqueue
// CHECK: simulation.nba.enqueue
// CHECK: simulation.call @unit_4(%arg0)
// CHECK: simulation.ref.store
// CHECK: simulation.ref.store
// CHECK-NOT: simulation.call @unit_4(

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.I <{definition_kind = 1 : i32, hierarchical_name = "I", name = "I", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.instance @s6.i0 <{hierarchical_name = "top.i0", is_uninstantiated = false, name = "i0", node_id = 6 : i64, referenced_path = "I", referenced_symbol = @s0.I}> {
          talos.sv.symbol.instance_body @s7.I <{hierarchical_name = "top.i0", name = "I", node_id = 7 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "I", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.i0, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.variable @s8.a <{hierarchical_name = "top.i0.a", lifetime = 1 : i32, name = "a", node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.variable @s9.d <{hierarchical_name = "top.i0.d", lifetime = 1 : i32, name = "d", node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.modport @s10.rw <{hierarchical_name = "top.i0.rw", name = "rw", node_id = 10 : i64}> {
              talos.sv.symbol.modport_port @s11.p <{hierarchical_name = "top.i0.rw.p", name = "p", node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {direction = 0 : i32, modport_explicit_connection} {
                talos.sv.expression.concatenation <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.i0.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.i0::@s7.I::@s8.a, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.i0.d", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.i0::@s7.I::@s9.d, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.symbol.modport_port @s12.o <{hierarchical_name = "top.i0.rw.o", name = "o", node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {direction = 1 : i32, modport_explicit_connection} {
                talos.sv.expression.concatenation <{node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.i0.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.i0::@s7.I::@s8.a, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.i0.d", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.i0::@s7.I::@s9.d, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s13.i1 <{hierarchical_name = "top.i1", is_uninstantiated = false, name = "i1", node_id = 19 : i64, referenced_path = "I", referenced_symbol = @s0.I}> {
          talos.sv.symbol.instance_body @s14.I <{hierarchical_name = "top.i1", name = "I", node_id = 20 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "I", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.i0, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.variable @s15.a <{hierarchical_name = "top.i1.a", lifetime = 1 : i32, name = "a", node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.variable @s16.d <{hierarchical_name = "top.i1.d", lifetime = 1 : i32, name = "d", node_id = 22 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.modport @s17.rw <{hierarchical_name = "top.i1.rw", name = "rw", node_id = 23 : i64}> {
              talos.sv.symbol.modport_port @s18.p <{hierarchical_name = "top.i1.rw.p", name = "p", node_id = 24 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {direction = 0 : i32, modport_explicit_connection} {
                talos.sv.expression.concatenation <{node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.i1.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.i1::@s14.I::@s15.a, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.i1.d", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.i1::@s14.I::@s16.d, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.symbol.modport_port @s19.o <{hierarchical_name = "top.i1.rw.o", name = "o", node_id = 28 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {direction = 1 : i32, modport_explicit_connection} {
                talos.sv.expression.concatenation <{node_id = 29 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.i1.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.i1::@s14.I::@s15.a, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.i1.d", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.i1::@s14.I::@s16.d, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s20.vifs <{hierarchical_name = "top.vifs", lifetime = 1 : i32, name = "vifs", node_id = 32 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">>}> {
          talos.sv.expression.simple_assignment_pattern <{node_id = 33 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">>}> attributes {is_signed = false} {
            talos.sv.expression.conversion <{node_id = 34 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">}> attributes {is_implicit = true, is_signed = false} {
              talos.sv.expression.arbitrary_symbol <{node_id = 35 : i64, referenced_path = "top.i0", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.i0, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.expression.conversion <{node_id = 36 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">}> attributes {is_implicit = true, is_signed = false} {
              talos.sv.expression.arbitrary_symbol <{node_id = 37 : i64, referenced_path = "top.i1", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.i1, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "">}> attributes {is_signed = false} {
              }
            }
          }
        }
        talos.sv.symbol.variable @s21.idx <{hierarchical_name = "top.idx", lifetime = 1 : i32, name = "idx", node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
        talos.sv.symbol.variable @s22.calls <{hierarchical_name = "top.calls", lifetime = 1 : i32, name = "calls", node_id = 40 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
        talos.sv.symbol.variable @s23.ccalls <{hierarchical_name = "top.ccalls", lifetime = 1 : i32, name = "ccalls", node_id = 42 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 43 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
        talos.sv.symbol.variable @s24.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 44 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s25.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 45 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.subroutine @s26.f <{hierarchical_name = "top.f", name = "f", node_id = 46 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s26.f::@s27.f, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 47 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 48 : i64}> {
              talos.sv.expression.unary_op <{node_id = 49 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.calls", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s22.calls, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.statement.return <{node_id = 51 : i64}> {
              talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.idx", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s21.idx, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s27.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 53 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s28.fc <{hierarchical_name = "top.fc", name = "fc", node_id = 54 : i64, return_variable_path = "top.fc.fc", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s28.fc::@s29.fc, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 55 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 56 : i64}> {
              talos.sv.expression.unary_op <{node_id = 57 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.ccalls", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s23.ccalls, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.statement.return <{node_id = 59 : i64}> {
              talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.idx", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s21.idx, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s29.fc <{hierarchical_name = "top.fc.fc", is_compiler_generated, name = "fc", node_id = 61 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.procedural_block @s30 <{hierarchical_name = "top", node_id = 62 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 63 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 64 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.c", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s25.c, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.range_select <{node_id = 66 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 67 : i64, referenced_path = "top.I.rw.p", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s32.I::@s35.rw::@s36.p, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false, member_name = "p", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "rw"} {
                  talos.sv.expression.element_select <{node_id = 68 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.vifs", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s20.vifs, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "fc", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 70 : i64, referenced_path = "top.fc", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s28.fc, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    }
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 71 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 72 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s31 <{hierarchical_name = "top", node_id = 73 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 74 : i64}> {
            talos.sv.statement.list <{node_id = 75 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 76 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 77 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 78 : i64, referenced_path = "top.r", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s24.r, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.member_access <{node_id = 79 : i64, referenced_path = "top.I.rw.p", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s32.I::@s35.rw::@s36.p, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false, member_name = "p", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "rw"} {
                    talos.sv.expression.element_select <{node_id = 80 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "top.vifs", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s20.vifs, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 82 : i64, referenced_path = "top.f", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s26.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 83 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 84 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 85 : i64, referenced_path = "top.I.rw.o", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s32.I::@s35.rw::@s37.o, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false, member_name = "o", virtual_interface_access_direction = 1 : i32, virtual_interface_modport = "rw"} {
                    talos.sv.expression.element_select <{node_id = 86 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 87 : i64, referenced_path = "top.vifs", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s20.vifs, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 88 : i64, referenced_path = "top.f", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s26.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 89 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "8'd53", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "8'd53", node_id = 90 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 91 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 92 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 93 : i64, referenced_path = "top.I.rw.o", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s32.I::@s35.rw::@s37.o, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false, member_name = "o", virtual_interface_access_direction = 1 : i32, virtual_interface_modport = "rw"} {
                    talos.sv.expression.element_select <{node_id = 94 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 95 : i64, referenced_path = "top.vifs", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s20.vifs, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 96 : i64, referenced_path = "top.f", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s26.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 97 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "8'd70", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "8'd70", node_id = 98 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 99 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 100 : i64, operator_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 101 : i64, referenced_path = "top.I.rw.o", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s32.I::@s35.rw::@s37.o, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false, member_name = "o", virtual_interface_access_direction = 1 : i32, virtual_interface_modport = "rw"} {
                    talos.sv.expression.element_select <{node_id = 102 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.vifs", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s20.vifs, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.virtual_interface<@s2.$root::@s5.top::@s6.i0, "rw">>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 104 : i64, referenced_path = "top.f", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s26.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                      }
                    }
                  }
                  talos.sv.expression.binary_op <{node_id = 105 : i64, operator_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    talos.sv.expression.l_value_reference <{node_id = 106 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 107 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "8'd17", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "8'd17", node_id = 108 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance_body @s32.I <{hierarchical_name = "top.I", name = "I", node_id = 109 : i64}> attributes {is_virtual_interface_type_instance = true, simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "I", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.i0, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.variable @s33.a <{hierarchical_name = "top.I.a", lifetime = 1 : i32, name = "a", node_id = 110 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
          }
          talos.sv.symbol.variable @s34.d <{hierarchical_name = "top.I.d", lifetime = 1 : i32, name = "d", node_id = 111 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
          }
          talos.sv.symbol.modport @s35.rw <{hierarchical_name = "top.I.rw", name = "rw", node_id = 112 : i64}> {
            talos.sv.symbol.modport_port @s36.p <{hierarchical_name = "top.I.rw.p", name = "p", node_id = 113 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {direction = 0 : i32, modport_explicit_connection} {
              talos.sv.expression.concatenation <{node_id = 114 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.I.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s32.I::@s33.a, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 116 : i64, referenced_path = "top.I.d", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s32.I::@s34.d, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.symbol.modport_port @s37.o <{hierarchical_name = "top.I.rw.o", name = "o", node_id = 117 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {direction = 1 : i32, modport_explicit_connection} {
              talos.sv.expression.concatenation <{node_id = 118 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 119 : i64, referenced_path = "top.I.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s32.I::@s33.a, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 120 : i64, referenced_path = "top.I.d", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s32.I::@s34.d, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

