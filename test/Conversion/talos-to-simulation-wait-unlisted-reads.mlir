// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A wait statement tests its condition in place and waits for a change of the
// storage that it read only where that is proven to be all that it read. The
// variables that the condition names are not all: it also reads the actual
// behind a nested select of a ref argument (IEEE 1800-2023 13.5.2), the sample
// of a clocking input (14.13) and the member that a virtual interface selects
// through a modport (25.9). An observer watches these.
//
//   interface I(input bit clk);
//     bit [2:0] v;
//     clocking cb @(posedge clk);
//       input v;
//     endclocking
//     modport p(input v);
//   endinterface
//   class C;
//     static int i;
//     task by_ref(ref bit a[2][2]);
//       wait (a[i][1]);
//     endtask
//   endclass
//   module top;
//     bit clk, z;
//     I ii(clk);
//     virtual I vif;
//     virtual I.p view;
//     C c;
//     bit m[2][2];
//     initial wait (vif.cb.v == 1);
//     initial wait (view.v[2] || z);
//     initial c.by_ref(m);
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[A:arg[0-9]+]]: !simulation.argument_ref<!simulation.unpacked_array<
// CHECK: %[[O:[0-9]+]] = simulation.observer.bind @{{[^ ]+}} values({{.*}}%[[A]]{{.*}}%[[A]]{{.*}} : {{.+}}) captures
// CHECK: simulation.suspend.observe %[[O]],

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[VIF:arg[0-9]+]]: !simulation.ref<!simulation.virtual_interface<
// CHECK: %[[O:[0-9]+]] = simulation.observer.bind @{{[^ ]+}} values(%[[VIF]], %[[VIF]], %{{[0-9]+}} : {{.+}}!simulation.ref<!simulation.packed_array<2 : 0 x i1>>) captures 1
// CHECK: simulation.suspend.observe %[[O]],

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[Z:arg[0-9]+]]: !simulation.ref<i1> {{[^%]+}}%[[VIEW:arg[0-9]+]]: !simulation.ref<!simulation.virtual_interface<
// CHECK: %[[O:[0-9]+]] = simulation.observer.bind @{{[^ ]+}} values(%[[Z]], %[[VIEW]], %[[Z]], %[[VIEW]], %{{[0-9]+}} : {{.+}}!simulation.ref<!simulation.packed_array<2 : 0 x i1>>) captures 2
// CHECK: simulation.suspend.observe %[[O]],

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.I <{definition_kind = 1 : i32, hierarchical_name = "I", name = "I", node_id = 0 : i64, original_source_range = !talos.source_range<"wr.sv", 1, 1, "wr.sv", 7, 13, "">, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 1, 1, "wr.sv", 7, 13, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64, original_source_range = !talos.source_range<"wr.sv", 14, 1, "wr.sv", 24, 10, "">, source_end_column = 10 : i64, source_end_line = 24 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 14, 1, "wr.sv", 24, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64, original_source_range = !talos.source_range<"wr.sv", 1, 1, "wr.sv", 25, 1, "">, source_end_column = 1 : i64, source_end_line = 25 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 1, 1, "wr.sv", 25, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.class_type @s4.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 4 : i64, original_source_range = !talos.source_range<"wr.sv", 8, 1, "wr.sv", 13, 9, "">, semantic_type = !talos.class_handle<@s2.$root::@s3::@s4.C>, source_end_column = 9 : i64, source_end_line = 13 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 8, 1, "wr.sv", 13, 9, "">, this_variable_path = "C::this", this_variable_symbol = @s2.$root::@s3::@s4.C::@s41.this}> {
        talos.sv.symbol.class_property @s5.i <{hierarchical_name = "C::i", lifetime = 1 : i32, name = "i", node_id = 5 : i64, original_source_range = !talos.source_range<"wr.sv", 9, 14, "wr.sv", 9, 15, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 15 : i64, source_end_line = 9 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 9, 14, "wr.sv", 9, 15, "">}> {
        }
        talos.sv.symbol.subroutine @s6.by_ref <{hierarchical_name = "C::by_ref", name = "by_ref", node_id = 6 : i64, original_source_range = !talos.source_range<"wr.sv", 10, 3, "wr.sv", 12, 10, "">, semantic_type = !talos.subroutine<(!talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.integral<1, false, false, 0 : 0, bit>>>) -> (), true>, source_end_column = 10 : i64, source_end_line = 12 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 10, 3, "wr.sv", 12, 10, "">, subroutine_kind = 1 : i32, this_variable_path = "C::by_ref.this", this_variable_symbol = @s2.$root::@s3::@s4.C::@s6.by_ref::@s8.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 7 : i64, original_source_range = !talos.source_range<"wr.sv", 11, 5, "wr.sv", 11, 20, "">, source_end_column = 20 : i64, source_end_line = 11 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 11, 5, "wr.sv", 11, 20, "">}> {
            talos.sv.expression.element_select <{node_id = 8 : i64, original_source_range = !talos.source_range<"wr.sv", 11, 11, "wr.sv", 11, 18, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 18 : i64, source_end_line = 11 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 11, 11, "wr.sv", 11, 18, "">}> attributes {is_signed = false} {
              talos.sv.expression.element_select <{node_id = 9 : i64, original_source_range = !talos.source_range<"wr.sv", 11, 11, "wr.sv", 11, 15, "">, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 15 : i64, source_end_line = 11 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 11, 11, "wr.sv", 11, 15, "">}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 10 : i64, original_source_range = !talos.source_range<"wr.sv", 11, 11, "wr.sv", 11, 12, "">, referenced_path = "C::by_ref.a", referenced_symbol = @s2.$root::@s3::@s4.C::@s6.by_ref::@s7.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.integral<1, false, false, 0 : 0, bit>>>, source_end_column = 12 : i64, source_end_line = 11 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 11, 11, "wr.sv", 11, 12, "">}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 11 : i64, original_source_range = !talos.source_range<"wr.sv", 11, 13, "wr.sv", 11, 14, "">, referenced_path = "C::i", referenced_symbol = @s2.$root::@s3::@s4.C::@s5.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 11 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 11, 13, "wr.sv", 11, 14, "">}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, original_source_range = !talos.source_range<"wr.sv", 11, 16, "wr.sv", 11, 17, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 17 : i64, source_end_line = 11 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 11, 16, "wr.sv", 11, 17, "">}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.empty <{node_id = 13 : i64, original_source_range = !talos.source_range<"wr.sv", 11, 19, "wr.sv", 11, 20, "">, source_end_column = 20 : i64, source_end_line = 11 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 11, 19, "wr.sv", 11, 20, "">}> {
            }
          }
          talos.sv.symbol.formal_argument @s7.a <{direction = 3 : i32, hierarchical_name = "C::by_ref.a", name = "a", node_id = 14 : i64, original_source_range = !talos.source_range<"wr.sv", 10, 23, "wr.sv", 10, 30, "">, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.integral<1, false, false, 0 : 0, bit>>>, source_end_column = 30 : i64, source_end_line = 10 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 10, 23, "wr.sv", 10, 30, "">}> {
          }
          talos.sv.symbol.variable @s8.this <{hierarchical_name = "C::by_ref.this", is_compiler_generated, is_const, name = "this", node_id = 15 : i64, original_source_range = !talos.source_range<"wr.sv", 8, 7, "wr.sv", 8, 7, "">, semantic_type = !talos.class_handle<@s2.$root::@s3::@s4.C>, source_end_column = 7 : i64, source_end_line = 8 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 8, 7, "wr.sv", 8, 7, "">}> {
          }
        }
        talos.sv.symbol.subroutine @s9.randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 16 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 17 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s10.pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 18 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 19 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s11.post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 20 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 21 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s12.get_randstate <{hierarchical_name = "C::get_randstate", is_builtin, name = "get_randstate", node_id = 22 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 23 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s13.set_randstate <{hierarchical_name = "C::set_randstate", is_builtin, name = "set_randstate", node_id = 24 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 25 : i64}> {
          }
          talos.sv.symbol.formal_argument @s14.state <{direction = 0 : i32, hierarchical_name = "C::set_randstate.state", name = "state", node_id = 26 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s15.srandom <{hierarchical_name = "C::srandom", is_builtin, name = "srandom", node_id = 27 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 28 : i64}> {
          }
          talos.sv.symbol.formal_argument @s16.seed <{direction = 0 : i32, hierarchical_name = "C::srandom.seed", name = "seed", node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s17.rand_mode <{hierarchical_name = "C::rand_mode", is_builtin, name = "rand_mode", node_id = 30 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 31 : i64}> {
          }
          talos.sv.symbol.formal_argument @s18.on_ff <{direction = 0 : i32, hierarchical_name = "C::rand_mode.on_ff", name = "on_ff", node_id = 32 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s19.constraint_mode <{hierarchical_name = "C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 33 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 34 : i64}> {
          }
          talos.sv.symbol.formal_argument @s20.on_ff <{direction = 0 : i32, hierarchical_name = "C::constraint_mode.on_ff", name = "on_ff", node_id = 35 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s41.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 82 : i64, original_source_range = !talos.source_range<"wr.sv", 8, 7, "wr.sv", 8, 7, "">, semantic_type = !talos.class_handle<@s2.$root::@s3::@s4.C>, source_end_column = 7 : i64, source_end_line = 8 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 8, 7, "wr.sv", 8, 7, "">}> {
        }
      }
    }
    talos.sv.symbol.instance @s21.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 36 : i64, original_source_range = !talos.source_range<"wr.sv", 14, 8, "wr.sv", 14, 8, "">, referenced_path = "top", referenced_symbol = @s1.top, source_end_column = 8 : i64, source_end_line = 14 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 14, 8, "wr.sv", 14, 8, "">}> {
      talos.sv.symbol.instance_body @s22.top <{hierarchical_name = "top", name = "top", node_id = 37 : i64, original_source_range = !talos.source_range<"wr.sv", 14, 1, "wr.sv", 24, 10, "">, source_end_column = 10 : i64, source_end_line = 24 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 14, 1, "wr.sv", 24, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s23.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 38 : i64, original_source_range = !talos.source_range<"wr.sv", 15, 7, "wr.sv", 15, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 15 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 15, 7, "wr.sv", 15, 10, "">}> {
        }
        talos.sv.symbol.variable @s24.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 39 : i64, original_source_range = !talos.source_range<"wr.sv", 15, 12, "wr.sv", 15, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 15 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 15, 12, "wr.sv", 15, 13, "">}> {
        }
        talos.sv.symbol.instance @s25.ii <{hierarchical_name = "top.ii", is_uninstantiated = false, name = "ii", node_id = 40 : i64, original_source_range = !talos.source_range<"wr.sv", 16, 5, "wr.sv", 16, 12, "">, referenced_path = "I", referenced_symbol = @s0.I, source_end_column = 12 : i64, source_end_line = 16 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 16, 5, "wr.sv", 16, 12, "">}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "clk", formal_ordinal = 0 : i64, formal_path = "top.ii.clk", formal_symbol = @s2.$root::@s21.top::@s22.top::@s25.ii::@s26.I::@s27.clk, formal_type = !talos.integral<1, false, false, 0 : 0, bit>, internal_path = "top.ii.clk", internal_symbol = @s2.$root::@s21.top::@s22.top::@s25.ii::@s26.I::@s28.clk, is_ansi = true, is_net = true, node_id = 41 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 42 : i64, original_source_range = !talos.source_range<"wr.sv", 16, 8, "wr.sv", 16, 11, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s23.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 11 : i64, source_end_line = 16 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 16, 8, "wr.sv", 16, 11, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s26.I <{hierarchical_name = "top.ii", name = "I", node_id = 43 : i64, original_source_range = !talos.source_range<"wr.sv", 1, 1, "wr.sv", 7, 13, "">, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 1, 1, "wr.sv", 7, 13, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "I", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s22.top::@s25.ii, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.port @s27.clk <{direction = 0 : i32, hierarchical_name = "top.ii.clk", name = "clk", node_id = 44 : i64, original_source_range = !talos.source_range<"wr.sv", 1, 23, "wr.sv", 1, 26, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 1 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 1, 23, "wr.sv", 1, 26, "">}> {
            }
            talos.sv.symbol.net @s28.clk <{hierarchical_name = "top.ii.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 45 : i64, original_source_range = !talos.source_range<"wr.sv", 1, 23, "wr.sv", 1, 26, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 1 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 1, 23, "wr.sv", 1, 26, "">}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.variable @s29.v <{hierarchical_name = "top.ii.v", lifetime = 1 : i32, name = "v", node_id = 46 : i64, original_source_range = !talos.source_range<"wr.sv", 2, 13, "wr.sv", 2, 14, "">, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 14 : i64, source_end_line = 2 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 2, 13, "wr.sv", 2, 14, "">}> {
            }
            talos.sv.symbol.clocking_block @s30.cb <{hierarchical_name = "top.ii.cb", is_default = false, is_global = false, name = "cb", node_id = 47 : i64, original_source_range = !talos.source_range<"wr.sv", 3, 3, "wr.sv", 5, 14, "">, source_end_column = 14 : i64, source_end_line = 5 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 3, 3, "wr.sv", 5, 14, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 48 : i64, original_source_range = !talos.source_range<"wr.sv", 3, 17, "wr.sv", 3, 28, "">, source_end_column = 28 : i64, source_end_line = 3 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 3, 17, "wr.sv", 3, 28, "">}> {
                talos.sv.expression.named_value <{node_id = 49 : i64, original_source_range = !talos.source_range<"wr.sv", 3, 25, "wr.sv", 3, 28, "">, referenced_path = "top.ii.clk", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s25.ii::@s26.I::@s28.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 3 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 3, 25, "wr.sv", 3, 28, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.clock_var @s31.v <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.ii.cb.v", input_edge = 0 : i32, lifetime = 1 : i32, name = "v", node_id = 50 : i64, original_source_range = !talos.source_range<"wr.sv", 4, 11, "wr.sv", 4, 12, "">, output_edge = 0 : i32, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 12 : i64, source_end_line = 4 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 4, 11, "wr.sv", 4, 12, "">}> {
                talos.sv.expression.named_value <{node_id = 51 : i64, original_source_range = !talos.source_range<"wr.sv", 4, 11, "wr.sv", 4, 12, "">, referenced_path = "top.ii.v", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s25.ii::@s26.I::@s29.v, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 12 : i64, source_end_line = 4 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 4, 11, "wr.sv", 4, 12, "">}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.symbol.modport @s32.p <{hierarchical_name = "top.ii.p", name = "p", node_id = 52 : i64, original_source_range = !talos.source_range<"wr.sv", 6, 11, "wr.sv", 6, 21, "">, source_end_column = 21 : i64, source_end_line = 6 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 6, 11, "wr.sv", 6, 21, "">}> {
              talos.sv.symbol.modport_port @s33.v <{hierarchical_name = "top.ii.p.v", name = "v", node_id = 53 : i64, original_source_range = !talos.source_range<"wr.sv", 6, 19, "wr.sv", 6, 20, "">, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 20 : i64, source_end_line = 6 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 6, 19, "wr.sv", 6, 20, "">}> attributes {direction = 0 : i32} {
                talos.sv.expression.named_value <{node_id = 54 : i64, original_source_range = !talos.source_range<"wr.sv", 6, 19, "wr.sv", 6, 20, "">, referenced_path = "top.ii.v", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s25.ii::@s26.I::@s29.v, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 20 : i64, source_end_line = 6 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 6, 19, "wr.sv", 6, 20, "">}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s34.vif <{hierarchical_name = "top.vif", lifetime = 1 : i32, name = "vif", node_id = 55 : i64, original_source_range = !talos.source_range<"wr.sv", 17, 13, "wr.sv", 17, 16, "">, semantic_type = !talos.virtual_interface<@s2.$root::@s22.top::@s25.ii, "">, source_end_column = 16 : i64, source_end_line = 17 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 17, 13, "wr.sv", 17, 16, "">}> {
        }
        talos.sv.symbol.variable @s35.view <{hierarchical_name = "top.view", lifetime = 1 : i32, name = "view", node_id = 56 : i64, original_source_range = !talos.source_range<"wr.sv", 18, 15, "wr.sv", 18, 19, "">, semantic_type = !talos.virtual_interface<@s2.$root::@s22.top::@s25.ii, "p">, source_end_column = 19 : i64, source_end_line = 18 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 18, 15, "wr.sv", 18, 19, "">}> {
        }
        talos.sv.symbol.variable @s36.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 57 : i64, original_source_range = !talos.source_range<"wr.sv", 19, 5, "wr.sv", 19, 6, "">, semantic_type = !talos.class_handle<@s2.$root::@s3::@s4.C>, source_end_column = 6 : i64, source_end_line = 19 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 19, 5, "wr.sv", 19, 6, "">}> {
        }
        talos.sv.symbol.variable @s37.m <{hierarchical_name = "top.m", lifetime = 1 : i32, name = "m", node_id = 58 : i64, original_source_range = !talos.source_range<"wr.sv", 20, 7, "wr.sv", 20, 14, "">, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.integral<1, false, false, 0 : 0, bit>>>, source_end_column = 14 : i64, source_end_line = 20 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 20, 7, "wr.sv", 20, 14, "">}> {
        }
        talos.sv.symbol.procedural_block @s38 <{hierarchical_name = "top", node_id = 59 : i64, original_source_range = !talos.source_range<"wr.sv", 21, 3, "wr.sv", 21, 32, "">, procedure_kind = 0 : i32, source_end_column = 32 : i64, source_end_line = 21 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 21, 3, "wr.sv", 21, 32, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 60 : i64, original_source_range = !talos.source_range<"wr.sv", 21, 11, "wr.sv", 21, 32, "">, source_end_column = 32 : i64, source_end_line = 21 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 21, 11, "wr.sv", 21, 32, "">}> {
            talos.sv.expression.binary_op <{node_id = 61 : i64, operator_kind = 9 : i32, original_source_range = !talos.source_range<"wr.sv", 21, 17, "wr.sv", 21, 30, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 30 : i64, source_end_line = 21 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 21, 17, "wr.sv", 21, 30, "">}> attributes {is_signed = false} {
              talos.sv.expression.conversion <{node_id = 62 : i64, original_source_range = !talos.source_range<"wr.sv", 21, 17, "wr.sv", 21, 25, "">, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 25 : i64, source_end_line = 21 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 21, 17, "wr.sv", 21, 25, "">}> attributes {is_implicit = true, is_signed = false} {
                talos.sv.expression.member_access <{node_id = 63 : i64, original_source_range = !talos.source_range<"wr.sv", 21, 17, "wr.sv", 21, 25, "">, referenced_path = "top.I.cb.v", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s42.I::@s46.cb::@s47.v, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 25 : i64, source_end_line = 21 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 21, 17, "wr.sv", 21, 25, "">}> attributes {is_signed = false, member_name = "v", virtual_interface_access_direction = 0 : i32, virtual_interface_clock_event_edge = 1 : i32, virtual_interface_clock_input_skew_edge = 0 : i32, virtual_interface_clock_input_skew_one_step, virtual_interface_clock_member = "clk", virtual_interface_clock_output_skew_delay = "0", virtual_interface_clock_output_skew_edge = 0 : i32, virtual_interface_clock_time_precision_fs = 1000000 : i64, virtual_interface_clock_time_unit_fs = 1000000 : i64, virtual_interface_clocking, virtual_interface_clocking_block = "cb", virtual_interface_clocking_signal_member = "v"} {
                  talos.sv.expression.named_value <{node_id = 64 : i64, original_source_range = !talos.source_range<"wr.sv", 21, 17, "wr.sv", 21, 20, "">, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s34.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s22.top::@s25.ii, "">, source_end_column = 20 : i64, source_end_line = 21 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 21, 17, "wr.sv", 21, 20, "">}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.expression.conversion <{node_id = 65 : i64, original_source_range = !talos.source_range<"wr.sv", 21, 29, "wr.sv", 21, 30, "">, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 30 : i64, source_end_line = 21 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 21, 29, "wr.sv", 21, 30, "">}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false, zero_extends} {
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 66 : i64, original_source_range = !talos.source_range<"wr.sv", 21, 29, "wr.sv", 21, 30, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 30 : i64, source_end_line = 21 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 21, 29, "wr.sv", 21, 30, "">}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.statement.empty <{node_id = 67 : i64, original_source_range = !talos.source_range<"wr.sv", 21, 31, "wr.sv", 21, 32, "">, source_end_column = 32 : i64, source_end_line = 21 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 21, 31, "wr.sv", 21, 32, "">}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s39 <{hierarchical_name = "top", node_id = 68 : i64, original_source_range = !talos.source_range<"wr.sv", 22, 3, "wr.sv", 22, 33, "">, procedure_kind = 0 : i32, source_end_column = 33 : i64, source_end_line = 22 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 22, 3, "wr.sv", 22, 33, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 69 : i64, original_source_range = !talos.source_range<"wr.sv", 22, 11, "wr.sv", 22, 33, "">, source_end_column = 33 : i64, source_end_line = 22 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 22, 11, "wr.sv", 22, 33, "">}> {
            talos.sv.expression.binary_op <{node_id = 70 : i64, operator_kind = 20 : i32, original_source_range = !talos.source_range<"wr.sv", 22, 17, "wr.sv", 22, 31, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 31 : i64, source_end_line = 22 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 22, 17, "wr.sv", 22, 31, "">}> attributes {is_signed = false} {
              talos.sv.expression.element_select <{node_id = 71 : i64, original_source_range = !talos.source_range<"wr.sv", 22, 17, "wr.sv", 22, 26, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 22 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 22, 17, "wr.sv", 22, 26, "">}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 72 : i64, original_source_range = !talos.source_range<"wr.sv", 22, 17, "wr.sv", 22, 23, "">, referenced_path = "top.I.p.v", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s42.I::@s48.p::@s49.v, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 23 : i64, source_end_line = 22 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 22, 17, "wr.sv", 22, 23, "">}> attributes {is_signed = false, member_name = "v", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "p"} {
                  talos.sv.expression.named_value <{node_id = 73 : i64, original_source_range = !talos.source_range<"wr.sv", 22, 17, "wr.sv", 22, 21, "">, referenced_path = "top.view", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s35.view, semantic_type = !talos.virtual_interface<@s2.$root::@s22.top::@s25.ii, "p">, source_end_column = 21 : i64, source_end_line = 22 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 22, 17, "wr.sv", 22, 21, "">}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 74 : i64, original_source_range = !talos.source_range<"wr.sv", 22, 24, "wr.sv", 22, 25, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 25 : i64, source_end_line = 22 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 22, 24, "wr.sv", 22, 25, "">}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.named_value <{node_id = 75 : i64, original_source_range = !talos.source_range<"wr.sv", 22, 30, "wr.sv", 22, 31, "">, referenced_path = "top.z", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s24.z, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 31 : i64, source_end_line = 22 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 22, 30, "wr.sv", 22, 31, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.empty <{node_id = 76 : i64, original_source_range = !talos.source_range<"wr.sv", 22, 32, "wr.sv", 22, 33, "">, source_end_column = 33 : i64, source_end_line = 22 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 22, 32, "wr.sv", 22, 33, "">}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s40 <{hierarchical_name = "top", node_id = 77 : i64, original_source_range = !talos.source_range<"wr.sv", 23, 3, "wr.sv", 23, 23, "">, procedure_kind = 0 : i32, source_end_column = 23 : i64, source_end_line = 23 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 23, 3, "wr.sv", 23, 23, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 78 : i64, original_source_range = !talos.source_range<"wr.sv", 23, 11, "wr.sv", 23, 23, "">, source_end_column = 23 : i64, source_end_line = 23 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 23, 11, "wr.sv", 23, 23, "">}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "by_ref", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 79 : i64, original_source_range = !talos.source_range<"wr.sv", 23, 11, "wr.sv", 23, 19, "">, referenced_path = "C::by_ref", referenced_symbol = @s2.$root::@s3::@s4.C::@s6.by_ref, semantic_type = !talos.void, source_end_column = 19 : i64, source_end_line = 23 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 23, 11, "wr.sv", 23, 19, "">, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 80 : i64, original_source_range = !talos.source_range<"wr.sv", 23, 11, "wr.sv", 23, 12, "">, referenced_path = "top.c", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s36.c, semantic_type = !talos.class_handle<@s2.$root::@s3::@s4.C>, source_end_column = 12 : i64, source_end_line = 23 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 23, 11, "wr.sv", 23, 12, "">}> attributes {is_signed = false} {
              }
              talos.sv.expression.named_value <{node_id = 81 : i64, original_source_range = !talos.source_range<"wr.sv", 23, 20, "wr.sv", 23, 21, "">, referenced_path = "top.m", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s37.m, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.integral<1, false, false, 0 : 0, bit>>>, source_end_column = 21 : i64, source_end_line = 23 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 23, 20, "wr.sv", 23, 21, "">}> attributes {is_signed = false} {
              }
            }
          }
        }
        talos.sv.symbol.instance_body @s42.I <{hierarchical_name = "top.I", name = "I", node_id = 83 : i64, original_source_range = !talos.source_range<"wr.sv", 1, 1, "wr.sv", 7, 13, "">, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 1, 1, "wr.sv", 7, 13, "">}> attributes {is_virtual_interface_type_instance = true, simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "I", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s22.top::@s25.ii, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.port @s43.clk <{direction = 0 : i32, hierarchical_name = "top.I.clk", name = "clk", node_id = 84 : i64, original_source_range = !talos.source_range<"wr.sv", 1, 23, "wr.sv", 1, 26, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 1 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 1, 23, "wr.sv", 1, 26, "">}> {
          }
          talos.sv.symbol.net @s44.clk <{hierarchical_name = "top.I.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 85 : i64, original_source_range = !talos.source_range<"wr.sv", 1, 23, "wr.sv", 1, 26, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 1 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 1, 23, "wr.sv", 1, 26, "">}> attributes {inferred_input_net} {
          }
          talos.sv.symbol.variable @s45.v <{hierarchical_name = "top.I.v", lifetime = 1 : i32, name = "v", node_id = 86 : i64, original_source_range = !talos.source_range<"wr.sv", 2, 13, "wr.sv", 2, 14, "">, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 14 : i64, source_end_line = 2 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 2, 13, "wr.sv", 2, 14, "">}> {
          }
          talos.sv.symbol.clocking_block @s46.cb <{hierarchical_name = "top.I.cb", is_default = false, is_global = false, name = "cb", node_id = 87 : i64, original_source_range = !talos.source_range<"wr.sv", 3, 3, "wr.sv", 5, 14, "">, source_end_column = 14 : i64, source_end_line = 5 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 3, 3, "wr.sv", 5, 14, "">}> {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 88 : i64, original_source_range = !talos.source_range<"wr.sv", 3, 17, "wr.sv", 3, 28, "">, source_end_column = 28 : i64, source_end_line = 3 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 3, 17, "wr.sv", 3, 28, "">}> {
              talos.sv.expression.named_value <{node_id = 89 : i64, original_source_range = !talos.source_range<"wr.sv", 3, 25, "wr.sv", 3, 28, "">, referenced_path = "top.I.clk", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s42.I::@s44.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 3 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 3, 25, "wr.sv", 3, 28, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.symbol.clock_var @s47.v <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.I.cb.v", input_edge = 0 : i32, lifetime = 1 : i32, name = "v", node_id = 90 : i64, original_source_range = !talos.source_range<"wr.sv", 4, 11, "wr.sv", 4, 12, "">, output_edge = 0 : i32, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 12 : i64, source_end_line = 4 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 4, 11, "wr.sv", 4, 12, "">}> {
              talos.sv.expression.named_value <{node_id = 91 : i64, original_source_range = !talos.source_range<"wr.sv", 4, 11, "wr.sv", 4, 12, "">, referenced_path = "top.I.v", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s42.I::@s45.v, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 12 : i64, source_end_line = 4 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 4, 11, "wr.sv", 4, 12, "">}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.modport @s48.p <{hierarchical_name = "top.I.p", name = "p", node_id = 92 : i64, original_source_range = !talos.source_range<"wr.sv", 6, 11, "wr.sv", 6, 21, "">, source_end_column = 21 : i64, source_end_line = 6 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 6, 11, "wr.sv", 6, 21, "">}> {
            talos.sv.symbol.modport_port @s49.v <{hierarchical_name = "top.I.p.v", name = "v", node_id = 93 : i64, original_source_range = !talos.source_range<"wr.sv", 6, 19, "wr.sv", 6, 20, "">, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 20 : i64, source_end_line = 6 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 6, 19, "wr.sv", 6, 20, "">}> attributes {direction = 0 : i32} {
              talos.sv.expression.named_value <{node_id = 94 : i64, original_source_range = !talos.source_range<"wr.sv", 6, 19, "wr.sv", 6, 20, "">, referenced_path = "top.I.v", referenced_symbol = @s2.$root::@s21.top::@s22.top::@s42.I::@s45.v, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 20 : i64, source_end_line = 6 : i64, source_file = "wr.sv", source_range = !talos.source_range<"wr.sv", 6, 19, "wr.sv", 6, 20, "">}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

