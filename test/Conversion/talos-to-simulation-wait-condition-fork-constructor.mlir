// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2, 8.7: a function in a wait condition that makes an object
// also evaluates the initializers of its properties, although the constructor is
// implicit and no call names it. The operands of the condition are v, which the
// initializer of C reads, and b. The object of D is made by the process that the
// function starts with fork ... join_none (9.3.2): w is no operand.
//
//   module top;
//     int v, w, k;
//     class C;
//       int x = v;
//     endclass
//     class D;
//       int x = w;
//     endclass
//     function automatic bit f(bit y);
//       C c;
//       c = new;
//       fork
//         begin automatic D d; d = new; k = d.x; end
//       join_none
//       return y || c.x == 3;
//     endfunction
//     bit b;
//     initial wait (f(b));
//   endmodule

// The condition has three captures, v, k and b, and watches the first and last.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[V:arg[0-9]+]]: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %[[K:arg[0-9]+]]: {{[^,]+}}, simulation.descriptor_id = 2 : i64}, %[[B:arg[0-9]+]]: {{[^,]+}}, simulation.descriptor_id = 3 : i64}
// CHECK: simulation.observer.bind @{{.+}} values(%[[V]], %[[K]], %[[B]], %[[V]], %[[B]], %{{[0-9]+}} : {{.+}}, !simulation.managed_watch) captures 3

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"c4.sv", 1, 1, "c4.sv", 19, 10, "">, source_end_column = 10 : i64, source_end_line = 19 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 1, 1, "c4.sv", 19, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"c4.sv", 1, 1, "c4.sv", 20, 1, "">, source_end_column = 1 : i64, source_end_line = 20 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 1, 1, "c4.sv", 20, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"c4.sv", 1, 8, "c4.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 1, 8, "c4.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"c4.sv", 1, 1, "c4.sv", 19, 10, "">, source_end_column = 10 : i64, source_end_line = 19 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 1, 1, "c4.sv", 19, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, original_source_range = !talos.source_range<"c4.sv", 2, 7, "c4.sv", 2, 8, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 8 : i64, source_end_line = 2 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 2, 7, "c4.sv", 2, 8, "">}> {
        }
        talos.sv.symbol.variable @s6.w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 6 : i64, original_source_range = !talos.source_range<"c4.sv", 2, 10, "c4.sv", 2, 11, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 11 : i64, source_end_line = 2 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 2, 10, "c4.sv", 2, 11, "">}> {
        }
        talos.sv.symbol.variable @s7.k <{hierarchical_name = "top.k", lifetime = 1 : i32, name = "k", node_id = 7 : i64, original_source_range = !talos.source_range<"c4.sv", 2, 13, "c4.sv", 2, 14, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 2 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 2, 13, "c4.sv", 2, 14, "">}> {
        }
        talos.sv.type.class_type @s8.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 8 : i64, original_source_range = !talos.source_range<"c4.sv", 3, 3, "c4.sv", 5, 11, "">, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.C>, source_end_column = 11 : i64, source_end_line = 5 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 3, 3, "c4.sv", 5, 11, "">, this_variable_path = "top.C::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.C::@s44.this}> {
          talos.sv.symbol.class_property @s9.x <{hierarchical_name = "top.C::x", name = "x", node_id = 9 : i64, original_source_range = !talos.source_range<"c4.sv", 4, 9, "c4.sv", 4, 14, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 4 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 4, 9, "c4.sv", 4, 14, "">}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, original_source_range = !talos.source_range<"c4.sv", 4, 13, "c4.sv", 4, 14, "">, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 4 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 4, 13, "c4.sv", 4, 14, "">}> attributes {is_signed = true} {
            }
          }
          talos.sv.symbol.subroutine @s10.randomize <{hierarchical_name = "top.C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 12 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s11.pre_randomize <{hierarchical_name = "top.C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 13 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 14 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s12.post_randomize <{hierarchical_name = "top.C::post_randomize", is_builtin, name = "post_randomize", node_id = 15 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 16 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s13.get_randstate <{hierarchical_name = "top.C::get_randstate", is_builtin, name = "get_randstate", node_id = 17 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 18 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s14.set_randstate <{hierarchical_name = "top.C::set_randstate", is_builtin, name = "set_randstate", node_id = 19 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 20 : i64}> {
            }
            talos.sv.symbol.formal_argument @s15.state <{direction = 0 : i32, hierarchical_name = "top.C::set_randstate.state", name = "state", node_id = 21 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s16.srandom <{hierarchical_name = "top.C::srandom", is_builtin, name = "srandom", node_id = 22 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 23 : i64}> {
            }
            talos.sv.symbol.formal_argument @s17.seed <{direction = 0 : i32, hierarchical_name = "top.C::srandom.seed", name = "seed", node_id = 24 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          talos.sv.symbol.subroutine @s18.rand_mode <{hierarchical_name = "top.C::rand_mode", is_builtin, name = "rand_mode", node_id = 25 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 26 : i64}> {
            }
            talos.sv.symbol.formal_argument @s19.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::rand_mode.on_ff", name = "on_ff", node_id = 27 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s20.constraint_mode <{hierarchical_name = "top.C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 28 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 29 : i64}> {
            }
            talos.sv.symbol.formal_argument @s21.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::constraint_mode.on_ff", name = "on_ff", node_id = 30 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.variable @s44.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 92 : i64, original_source_range = !talos.source_range<"c4.sv", 3, 9, "c4.sv", 3, 9, "">, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.C>, source_end_column = 9 : i64, source_end_line = 3 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 3, 9, "c4.sv", 3, 9, "">}> {
          }
        }
        talos.sv.type.class_type @s22.D <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.D", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 31 : i64, original_source_range = !talos.source_range<"c4.sv", 6, 3, "c4.sv", 8, 11, "">, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.D>, source_end_column = 11 : i64, source_end_line = 8 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 6, 3, "c4.sv", 8, 11, "">, this_variable_path = "top.D::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s22.D::@s45.this}> {
          talos.sv.symbol.class_property @s23.x <{hierarchical_name = "top.D::x", name = "x", node_id = 32 : i64, original_source_range = !talos.source_range<"c4.sv", 7, 9, "c4.sv", 7, 14, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 7 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 7, 9, "c4.sv", 7, 14, "">}> {
            talos.sv.expression.named_value <{node_id = 33 : i64, original_source_range = !talos.source_range<"c4.sv", 7, 13, "c4.sv", 7, 14, "">, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.w, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 7 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 7, 13, "c4.sv", 7, 14, "">}> attributes {is_signed = true} {
            }
          }
          talos.sv.symbol.subroutine @s24.randomize <{hierarchical_name = "top.D::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 34 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 35 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s25.pre_randomize <{hierarchical_name = "top.D::pre_randomize", is_builtin, name = "pre_randomize", node_id = 36 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 37 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s26.post_randomize <{hierarchical_name = "top.D::post_randomize", is_builtin, name = "post_randomize", node_id = 38 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 39 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s27.get_randstate <{hierarchical_name = "top.D::get_randstate", is_builtin, name = "get_randstate", node_id = 40 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 41 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s28.set_randstate <{hierarchical_name = "top.D::set_randstate", is_builtin, name = "set_randstate", node_id = 42 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 43 : i64}> {
            }
            talos.sv.symbol.formal_argument @s29.state <{direction = 0 : i32, hierarchical_name = "top.D::set_randstate.state", name = "state", node_id = 44 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s30.srandom <{hierarchical_name = "top.D::srandom", is_builtin, name = "srandom", node_id = 45 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 46 : i64}> {
            }
            talos.sv.symbol.formal_argument @s31.seed <{direction = 0 : i32, hierarchical_name = "top.D::srandom.seed", name = "seed", node_id = 47 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          talos.sv.symbol.subroutine @s32.rand_mode <{hierarchical_name = "top.D::rand_mode", is_builtin, name = "rand_mode", node_id = 48 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 49 : i64}> {
            }
            talos.sv.symbol.formal_argument @s33.on_ff <{direction = 0 : i32, hierarchical_name = "top.D::rand_mode.on_ff", name = "on_ff", node_id = 50 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s34.constraint_mode <{hierarchical_name = "top.D::constraint_mode", is_builtin, name = "constraint_mode", node_id = 51 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 52 : i64}> {
            }
            talos.sv.symbol.formal_argument @s35.on_ff <{direction = 0 : i32, hierarchical_name = "top.D::constraint_mode.on_ff", name = "on_ff", node_id = 53 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.variable @s45.this <{hierarchical_name = "top.D::this", is_compiler_generated, is_const, name = "this", node_id = 93 : i64, original_source_range = !talos.source_range<"c4.sv", 6, 9, "c4.sv", 6, 9, "">, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.D>, source_end_column = 9 : i64, source_end_line = 6 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 6, 9, "c4.sv", 6, 9, "">}> {
          }
        }
        talos.sv.symbol.subroutine @s36.f <{hierarchical_name = "top.f", name = "f", node_id = 54 : i64, original_source_range = !talos.source_range<"c4.sv", 9, 3, "c4.sv", 16, 14, "">, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s36.f::@s38.f, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.integral<1, false, false, 0 : 0, bit>, false>, source_end_column = 14 : i64, source_end_line = 16 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 9, 3, "c4.sv", 16, 14, "">, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 55 : i64, original_source_range = !talos.source_range<"c4.sv", 10, 7, "c4.sv", 15, 26, "">, source_end_column = 26 : i64, source_end_line = 15 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 10, 7, "c4.sv", 15, 26, "">}> {
            talos.sv.statement.variable_declaration <{node_id = 56 : i64, original_source_range = !talos.source_range<"c4.sv", 10, 7, "c4.sv", 10, 8, "">, referenced_path = "top.f.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.f::@s39.c, source_end_column = 8 : i64, source_end_line = 10 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 10, 7, "c4.sv", 10, 8, "">}> {
            }
            talos.sv.statement.expression_statement <{node_id = 57 : i64, original_source_range = !talos.source_range<"c4.sv", 11, 5, "c4.sv", 11, 13, "">, source_end_column = 13 : i64, source_end_line = 11 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 11, 5, "c4.sv", 11, 13, "">}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 58 : i64, original_source_range = !talos.source_range<"c4.sv", 11, 5, "c4.sv", 11, 12, "">, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.C>, source_end_column = 12 : i64, source_end_line = 11 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 11, 5, "c4.sv", 11, 12, "">}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 59 : i64, original_source_range = !talos.source_range<"c4.sv", 11, 5, "c4.sv", 11, 6, "">, referenced_path = "top.f.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.f::@s39.c, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.C>, source_end_column = 6 : i64, source_end_line = 11 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 11, 5, "c4.sv", 11, 6, "">}> attributes {is_signed = false} {
                }
                talos.sv.expression.new_class <{is_super_class = false, node_id = 60 : i64, original_source_range = !talos.source_range<"c4.sv", 11, 9, "c4.sv", 11, 12, "">, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.C>, source_end_column = 12 : i64, source_end_line = 11 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 11, 9, "c4.sv", 11, 12, "">}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.block <{block_kind = 3 : i32, node_id = 61 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 7, "c4.sv", 13, 49, "">, source_end_column = 49 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 7, "c4.sv", 13, 49, "">}> {
              talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s36.f::@s40, node_id = 62 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 7, "c4.sv", 13, 49, "">, source_end_column = 49 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 7, "c4.sv", 13, 49, "">}> {
                talos.sv.statement.list <{node_id = 63 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 7, "c4.sv", 13, 49, "">, source_end_column = 49 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 7, "c4.sv", 13, 49, "">}> {
                  talos.sv.statement.variable_declaration <{node_id = 64 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 25, "c4.sv", 13, 26, "">, referenced_path = "top.f.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.f::@s40::@s41.d, source_end_column = 26 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 25, "c4.sv", 13, 26, "">}> {
                  }
                  talos.sv.statement.expression_statement <{node_id = 65 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 28, "c4.sv", 13, 36, "">, source_end_column = 36 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 28, "c4.sv", 13, 36, "">}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 66 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 28, "c4.sv", 13, 35, "">, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.D>, source_end_column = 35 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 28, "c4.sv", 13, 35, "">}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 67 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 28, "c4.sv", 13, 29, "">, referenced_path = "top.f.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.f::@s40::@s41.d, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.D>, source_end_column = 29 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 28, "c4.sv", 13, 29, "">}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.new_class <{is_super_class = false, node_id = 68 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 32, "c4.sv", 13, 35, "">, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.D>, source_end_column = 35 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 32, "c4.sv", 13, 35, "">}> attributes {is_signed = false} {
                      }
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 69 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 37, "c4.sv", 13, 45, "">, source_end_column = 45 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 37, "c4.sv", 13, 45, "">}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 70 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 37, "c4.sv", 13, 44, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 44 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 37, "c4.sv", 13, 44, "">}> attributes {is_signed = true} {
                      talos.sv.expression.named_value <{node_id = 71 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 37, "c4.sv", 13, 38, "">, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.k, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 38 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 37, "c4.sv", 13, 38, "">}> attributes {is_signed = true} {
                      }
                      talos.sv.expression.member_access <{node_id = 72 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 41, "c4.sv", 13, 44, "">, referenced_path = "top.D::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.D::@s23.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 44 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 41, "c4.sv", 13, 44, "">}> attributes {is_signed = true, member_name = "x"} {
                        talos.sv.expression.named_value <{node_id = 73 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 41, "c4.sv", 13, 42, "">, referenced_path = "top.f.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.f::@s40::@s41.d, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.D>, source_end_column = 42 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 41, "c4.sv", 13, 42, "">}> attributes {is_signed = false} {
                        }
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.return <{node_id = 74 : i64, original_source_range = !talos.source_range<"c4.sv", 15, 5, "c4.sv", 15, 26, "">, source_end_column = 26 : i64, source_end_line = 15 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 15, 5, "c4.sv", 15, 26, "">}> {
              talos.sv.expression.binary_op <{node_id = 75 : i64, operator_kind = 20 : i32, original_source_range = !talos.source_range<"c4.sv", 15, 12, "c4.sv", 15, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 15 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 15, 12, "c4.sv", 15, 25, "">}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 76 : i64, original_source_range = !talos.source_range<"c4.sv", 15, 12, "c4.sv", 15, 13, "">, referenced_path = "top.f.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.f::@s37.y, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 15 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 15, 12, "c4.sv", 15, 13, "">}> attributes {is_signed = false} {
                }
                talos.sv.expression.binary_op <{node_id = 77 : i64, operator_kind = 9 : i32, original_source_range = !talos.source_range<"c4.sv", 15, 17, "c4.sv", 15, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 15 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 15, 17, "c4.sv", 15, 25, "">}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 78 : i64, original_source_range = !talos.source_range<"c4.sv", 15, 17, "c4.sv", 15, 20, "">, referenced_path = "top.C::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.C::@s9.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 20 : i64, source_end_line = 15 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 15, 17, "c4.sv", 15, 20, "">}> attributes {is_signed = true, member_name = "x"} {
                    talos.sv.expression.named_value <{node_id = 79 : i64, original_source_range = !talos.source_range<"c4.sv", 15, 17, "c4.sv", 15, 18, "">, referenced_path = "top.f.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.f::@s39.c, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.C>, source_end_column = 18 : i64, source_end_line = 15 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 15, 17, "c4.sv", 15, 18, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 80 : i64, original_source_range = !talos.source_range<"c4.sv", 15, 24, "c4.sv", 15, 25, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 25 : i64, source_end_line = 15 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 15, 24, "c4.sv", 15, 25, "">}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s37.y <{direction = 0 : i32, hierarchical_name = "top.f.y", name = "y", node_id = 81 : i64, original_source_range = !talos.source_range<"c4.sv", 9, 32, "c4.sv", 9, 33, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 9 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 9, 32, "c4.sv", 9, 33, "">}> {
          }
          talos.sv.symbol.variable @s38.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 82 : i64, original_source_range = !talos.source_range<"c4.sv", 9, 26, "c4.sv", 9, 26, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 9 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 9, 26, "c4.sv", 9, 26, "">}> {
          }
          talos.sv.symbol.variable @s39.c <{hierarchical_name = "top.f.c", name = "c", node_id = 83 : i64, original_source_range = !talos.source_range<"c4.sv", 10, 7, "c4.sv", 10, 8, "">, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.C>, source_end_column = 8 : i64, source_end_line = 10 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 10, 7, "c4.sv", 10, 8, "">}> {
          }
          talos.sv.symbol.statement_block @s40 <{block_kind = 0 : i32, hierarchical_name = "top.f", node_id = 84 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 7, "c4.sv", 13, 49, "">, source_end_column = 49 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 7, "c4.sv", 13, 49, "">}> {
            talos.sv.symbol.variable @s41.d <{hierarchical_name = "top.f.d", name = "d", node_id = 85 : i64, original_source_range = !talos.source_range<"c4.sv", 13, 25, "c4.sv", 13, 26, "">, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.D>, source_end_column = 26 : i64, source_end_line = 13 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 13, 25, "c4.sv", 13, 26, "">}> {
            }
          }
        }
        talos.sv.symbol.variable @s42.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 86 : i64, original_source_range = !talos.source_range<"c4.sv", 17, 7, "c4.sv", 17, 8, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 8 : i64, source_end_line = 17 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 17, 7, "c4.sv", 17, 8, "">}> {
        }
        talos.sv.symbol.procedural_block @s43 <{hierarchical_name = "top", node_id = 87 : i64, original_source_range = !talos.source_range<"c4.sv", 18, 3, "c4.sv", 18, 23, "">, procedure_kind = 0 : i32, source_end_column = 23 : i64, source_end_line = 18 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 18, 3, "c4.sv", 18, 23, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 88 : i64, original_source_range = !talos.source_range<"c4.sv", 18, 11, "c4.sv", 18, 23, "">, source_end_column = 23 : i64, source_end_line = 18 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 18, 11, "c4.sv", 18, 23, "">}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 89 : i64, original_source_range = !talos.source_range<"c4.sv", 18, 17, "c4.sv", 18, 21, "">, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.f, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 18 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 18, 17, "c4.sv", 18, 21, "">, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 90 : i64, original_source_range = !talos.source_range<"c4.sv", 18, 19, "c4.sv", 18, 20, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 20 : i64, source_end_line = 18 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 18, 19, "c4.sv", 18, 20, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.empty <{node_id = 91 : i64, original_source_range = !talos.source_range<"c4.sv", 18, 22, "c4.sv", 18, 23, "">, source_end_column = 23 : i64, source_end_line = 18 : i64, source_file = "c4.sv", source_range = !talos.source_range<"c4.sv", 18, 22, "c4.sv", 18, 23, "">}> {
            }
          }
        }
      }
    }
  }
}

