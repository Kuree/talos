// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2, 13.5.2: a class property that a function in an event
// expression gets by const ref is watched like one that the expression names.
//
// module top;
//   class C;
//     int v;
//   endclass
//   C o;
//   function automatic int read(const ref int a);
//     return a;
//   endfunction
//   initial @(read(o.v));
// endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: cf.cond_br
// CHECK: %[[FIELD:.*]] = simulation.class.field_ref %{{.*}}[@__talos_class_s5_C_field_0]
// CHECK-NEXT: %[[WATCH:.*]] = simulation.managed.watch field %[[FIELD]]
// CHECK-NEXT: simulation.observer.bind @[[OBSERVER:.*]] values(%arg1, %arg1, %[[WATCH]] :
// CHECK: simulation.func private @[[OBSERVER]](
// CHECK: %[[READ:.*]] = simulation.managed.watch field
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[READ]]

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.type.class_type @s5.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>, this_variable_path = "top.C::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s24.this}> {
          talos.sv.symbol.class_property @s6.v <{hierarchical_name = "top.C::v", name = "v", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
          talos.sv.symbol.subroutine @s7.randomize <{hierarchical_name = "top.C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 7 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 8 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s8.pre_randomize <{hierarchical_name = "top.C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 10 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s9.post_randomize <{hierarchical_name = "top.C::post_randomize", is_builtin, name = "post_randomize", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 12 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s10.get_randstate <{hierarchical_name = "top.C::get_randstate", is_builtin, name = "get_randstate", node_id = 13 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 14 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s11.set_randstate <{hierarchical_name = "top.C::set_randstate", is_builtin, name = "set_randstate", node_id = 15 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 16 : i64}> {
            }
            talos.sv.symbol.formal_argument @s12.state <{direction = 0 : i32, hierarchical_name = "top.C::set_randstate.state", name = "state", node_id = 17 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s13.srandom <{hierarchical_name = "top.C::srandom", is_builtin, name = "srandom", node_id = 18 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 19 : i64}> {
            }
            talos.sv.symbol.formal_argument @s14.seed <{direction = 0 : i32, hierarchical_name = "top.C::srandom.seed", name = "seed", node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          talos.sv.symbol.subroutine @s15.rand_mode <{hierarchical_name = "top.C::rand_mode", is_builtin, name = "rand_mode", node_id = 21 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 22 : i64}> {
            }
            talos.sv.symbol.formal_argument @s16.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::rand_mode.on_ff", name = "on_ff", node_id = 23 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s17.constraint_mode <{hierarchical_name = "top.C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 24 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 25 : i64}> {
            }
            talos.sv.symbol.formal_argument @s18.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::constraint_mode.on_ff", name = "on_ff", node_id = 26 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.variable @s24.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 40 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
          }
        }
        talos.sv.symbol.variable @s19.o <{hierarchical_name = "top.o", lifetime = 1 : i32, name = "o", node_id = 27 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
        }
        talos.sv.symbol.subroutine @s20.read <{hierarchical_name = "top.read", name = "read", node_id = 28 : i64, return_variable_path = "top.read.read", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s20.read::@s22.read, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 29 : i64}> {
            talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.read.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.read::@s21.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            }
          }
          talos.sv.symbol.formal_argument @s21.a <{direction = 3 : i32, hierarchical_name = "top.read.a", is_const, name = "a", node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
          talos.sv.symbol.variable @s22.read <{hierarchical_name = "top.read.read", is_compiler_generated, name = "read", node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.procedural_block @s23 <{hierarchical_name = "top", node_id = 33 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 34 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 35 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "read", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 36 : i64, referenced_path = "top.read", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.read, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 37 : i64, referenced_path = "top.C::v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s6.v, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "v"} {
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s19.o, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> attributes {is_signed = false} {
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 39 : i64}> {
            }
          }
        }
      }
    }
  }
}

