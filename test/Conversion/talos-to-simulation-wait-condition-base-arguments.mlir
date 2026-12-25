// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 8.17, 9.4.3: a constructor evaluates the arguments that the
// class gives its base class with `extends`. So the condition, which constructs
// two objects, reads `go` and `stop`, also where the constructor is implicit.
//
//   module m;
//     bit go, stop, dummy;
//     function automatic bit read_go(); return go; endfunction
//     class Base;
//       bit x;
//       function new(bit a); x = a; endfunction
//     endclass
//     class Explicit extends Base(read_go());
//       function new(); endfunction
//     endclass
//     class Implicit extends Base(stop);
//     endclass
//     function automatic bit f(bit d);
//       Explicit e; Implicit i;
//       e = new; i = new;
//       return e.x || i.x || d;
//     endfunction
//     initial wait (f(dummy));
//   endmodule

// CHECK: simulation.observer.bind @{{.+}} values(%[[GO:arg[0-9]+]], %[[STOP:arg[0-9]+]], %[[DUMMY:arg[0-9]+]], %[[GO]], %[[STOP]], %[[DUMMY]], %{{[0-9]+}} : {{.+}}, !simulation.managed_watch) captures 3

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s4.m <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "m", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.go <{hierarchical_name = "m.go", lifetime = 1 : i32, name = "go", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.stop <{hierarchical_name = "m.stop", lifetime = 1 : i32, name = "stop", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s7.dummy <{hierarchical_name = "m.dummy", lifetime = 1 : i32, name = "dummy", node_id = 7 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.subroutine @s8.read_go <{hierarchical_name = "m.read_go", name = "read_go", node_id = 8 : i64, return_variable_path = "m.read_go.read_go", return_variable_symbol = @s1.$root::@s3.m::@s4.m::@s8.read_go::@s9.read_go, semantic_type = !talos.subroutine<() -> !talos.integral<1, false, false, 0 : 0, bit>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 9 : i64}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "m.go", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s5.go, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.variable @s9.read_go <{hierarchical_name = "m.read_go.read_go", is_compiler_generated, name = "read_go", node_id = 11 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.type.class_type @s10.Base <{bitstream_width = 1 : i64, constructor_path = "m.Base::new", constructor_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s12.new, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "m.Base", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Base", node_id = 12 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s10.Base>, this_variable_path = "m.Base::this", this_variable_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s63.this}> {
          talos.sv.symbol.class_property @s11.x <{hierarchical_name = "m.Base::x", name = "x", node_id = 13 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
          talos.sv.symbol.subroutine @s12.new <{hierarchical_name = "m.Base::new", is_constructor, name = "new", node_id = 14 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "m.Base::new.this", this_variable_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s12.new::@s14.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "m.Base::x", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s11.x, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "m.Base::new.a", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s12.new::@s13.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.symbol.formal_argument @s13.a <{direction = 0 : i32, hierarchical_name = "m.Base::new.a", name = "a", node_id = 19 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
            talos.sv.symbol.variable @s14.this <{hierarchical_name = "m.Base::new.this", is_compiler_generated, is_const, name = "this", node_id = 20 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s10.Base>}> {
            }
          }
          talos.sv.symbol.subroutine @s15.randomize <{hierarchical_name = "m.Base::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 21 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 22 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s16.pre_randomize <{hierarchical_name = "m.Base::pre_randomize", is_builtin, name = "pre_randomize", node_id = 23 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 24 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s17.post_randomize <{hierarchical_name = "m.Base::post_randomize", is_builtin, name = "post_randomize", node_id = 25 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 26 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s18.get_randstate <{hierarchical_name = "m.Base::get_randstate", is_builtin, name = "get_randstate", node_id = 27 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 28 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s19.set_randstate <{hierarchical_name = "m.Base::set_randstate", is_builtin, name = "set_randstate", node_id = 29 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 30 : i64}> {
            }
            talos.sv.symbol.formal_argument @s20.state <{direction = 0 : i32, hierarchical_name = "m.Base::set_randstate.state", name = "state", node_id = 31 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s21.srandom <{hierarchical_name = "m.Base::srandom", is_builtin, name = "srandom", node_id = 32 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 33 : i64}> {
            }
            talos.sv.symbol.formal_argument @s22.seed <{direction = 0 : i32, hierarchical_name = "m.Base::srandom.seed", name = "seed", node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          talos.sv.symbol.subroutine @s23.rand_mode <{hierarchical_name = "m.Base::rand_mode", is_builtin, name = "rand_mode", node_id = 35 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 36 : i64}> {
            }
            talos.sv.symbol.formal_argument @s24.on_ff <{direction = 0 : i32, hierarchical_name = "m.Base::rand_mode.on_ff", name = "on_ff", node_id = 37 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s25.constraint_mode <{hierarchical_name = "m.Base::constraint_mode", is_builtin, name = "constraint_mode", node_id = 38 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 39 : i64}> {
            }
            talos.sv.symbol.formal_argument @s26.on_ff <{direction = 0 : i32, hierarchical_name = "m.Base::constraint_mode.on_ff", name = "on_ff", node_id = 40 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.variable @s63.this <{hierarchical_name = "m.Base::this", is_compiler_generated, is_const, name = "this", node_id = 124 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s10.Base>}> {
          }
        }
        talos.sv.type.class_type @s27.Explicit <{base_class = !talos.class_handle<@s1.$root::@s4.m::@s10.Base>, bitstream_width = 1 : i64, constructor_path = "m.Explicit::new", constructor_symbol = @s1.$root::@s3.m::@s4.m::@s27.Explicit::@s29.new, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = true, has_cycles = false, hierarchical_name = "m.Explicit", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Explicit", node_id = 41 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s27.Explicit>, this_variable_path = "m.Explicit::this", this_variable_symbol = @s1.$root::@s3.m::@s4.m::@s27.Explicit::@s64.this}> {
          talos.sv.source.class_extends <{base_definition = @s1.$root::@s3.m::@s4.m::@s10.Base, constructor_arguments = "(read_go())", node_id = 42 : i64}> {
          }
          talos.sv.symbol.transparent_member @s28.x <{hierarchical_name = "m.Explicit::x", name = "x", node_id = 43 : i64}> {
          }
          talos.sv.symbol.subroutine @s29.new <{hierarchical_name = "m.Explicit::new", is_constructor, name = "new", node_id = 44 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "m.Explicit::new.this", this_variable_symbol = @s1.$root::@s3.m::@s4.m::@s27.Explicit::@s29.new::@s30.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 45 : i64}> {
            }
            talos.sv.symbol.variable @s30.this <{hierarchical_name = "m.Explicit::new.this", is_compiler_generated, is_const, name = "this", node_id = 46 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s27.Explicit>}> {
            }
          }
          talos.sv.symbol.subroutine @s31.randomize <{hierarchical_name = "m.Explicit::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 47 : i64, override_path = "m.Base::randomize", override_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s15.randomize, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 48 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s32.pre_randomize <{hierarchical_name = "m.Explicit::pre_randomize", is_builtin, name = "pre_randomize", node_id = 49 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 50 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s33.post_randomize <{hierarchical_name = "m.Explicit::post_randomize", is_builtin, name = "post_randomize", node_id = 51 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 52 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s34.get_randstate <{hierarchical_name = "m.Explicit::get_randstate", is_builtin, name = "get_randstate", node_id = 53 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 54 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s35.set_randstate <{hierarchical_name = "m.Explicit::set_randstate", is_builtin, name = "set_randstate", node_id = 55 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 56 : i64}> {
            }
            talos.sv.symbol.formal_argument @s36.state <{direction = 0 : i32, hierarchical_name = "m.Explicit::set_randstate.state", name = "state", node_id = 57 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s37.srandom <{hierarchical_name = "m.Explicit::srandom", is_builtin, name = "srandom", node_id = 58 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 59 : i64}> {
            }
            talos.sv.symbol.formal_argument @s38.seed <{direction = 0 : i32, hierarchical_name = "m.Explicit::srandom.seed", name = "seed", node_id = 60 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          talos.sv.symbol.subroutine @s39.rand_mode <{hierarchical_name = "m.Explicit::rand_mode", is_builtin, name = "rand_mode", node_id = 61 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 62 : i64}> {
            }
            talos.sv.symbol.formal_argument @s40.on_ff <{direction = 0 : i32, hierarchical_name = "m.Explicit::rand_mode.on_ff", name = "on_ff", node_id = 63 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s41.constraint_mode <{hierarchical_name = "m.Explicit::constraint_mode", is_builtin, name = "constraint_mode", node_id = 64 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 65 : i64}> {
            }
            talos.sv.symbol.formal_argument @s42.on_ff <{direction = 0 : i32, hierarchical_name = "m.Explicit::constraint_mode.on_ff", name = "on_ff", node_id = 66 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "new", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 67 : i64, referenced_path = "m.Base::new", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s12.new, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "read_go", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 68 : i64, referenced_path = "m.read_go", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s8.read_go, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.variable @s64.this <{hierarchical_name = "m.Explicit::this", is_compiler_generated, is_const, name = "this", node_id = 125 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s27.Explicit>}> {
          }
        }
        talos.sv.type.class_type @s43.Implicit <{base_class = !talos.class_handle<@s1.$root::@s4.m::@s10.Base>, bitstream_width = 1 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = true, has_cycles = false, hierarchical_name = "m.Implicit", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Implicit", node_id = 69 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s43.Implicit>, this_variable_path = "m.Implicit::this", this_variable_symbol = @s1.$root::@s3.m::@s4.m::@s43.Implicit::@s65.this}> {
          talos.sv.source.class_extends <{base_definition = @s1.$root::@s3.m::@s4.m::@s10.Base, constructor_arguments = "(stop)", node_id = 70 : i64}> {
          }
          talos.sv.symbol.transparent_member @s44.x <{hierarchical_name = "m.Implicit::x", name = "x", node_id = 71 : i64}> {
          }
          talos.sv.symbol.subroutine @s45.randomize <{hierarchical_name = "m.Implicit::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 72 : i64, override_path = "m.Base::randomize", override_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s15.randomize, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 73 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s46.pre_randomize <{hierarchical_name = "m.Implicit::pre_randomize", is_builtin, name = "pre_randomize", node_id = 74 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 75 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s47.post_randomize <{hierarchical_name = "m.Implicit::post_randomize", is_builtin, name = "post_randomize", node_id = 76 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 77 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s48.get_randstate <{hierarchical_name = "m.Implicit::get_randstate", is_builtin, name = "get_randstate", node_id = 78 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 79 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s49.set_randstate <{hierarchical_name = "m.Implicit::set_randstate", is_builtin, name = "set_randstate", node_id = 80 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 81 : i64}> {
            }
            talos.sv.symbol.formal_argument @s50.state <{direction = 0 : i32, hierarchical_name = "m.Implicit::set_randstate.state", name = "state", node_id = 82 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s51.srandom <{hierarchical_name = "m.Implicit::srandom", is_builtin, name = "srandom", node_id = 83 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 84 : i64}> {
            }
            talos.sv.symbol.formal_argument @s52.seed <{direction = 0 : i32, hierarchical_name = "m.Implicit::srandom.seed", name = "seed", node_id = 85 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          talos.sv.symbol.subroutine @s53.rand_mode <{hierarchical_name = "m.Implicit::rand_mode", is_builtin, name = "rand_mode", node_id = 86 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 87 : i64}> {
            }
            talos.sv.symbol.formal_argument @s54.on_ff <{direction = 0 : i32, hierarchical_name = "m.Implicit::rand_mode.on_ff", name = "on_ff", node_id = 88 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s55.constraint_mode <{hierarchical_name = "m.Implicit::constraint_mode", is_builtin, name = "constraint_mode", node_id = 89 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 90 : i64}> {
            }
            talos.sv.symbol.formal_argument @s56.on_ff <{direction = 0 : i32, hierarchical_name = "m.Implicit::constraint_mode.on_ff", name = "on_ff", node_id = 91 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "new", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 92 : i64, referenced_path = "m.Base::new", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s12.new, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "m.stop", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s6.stop, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.variable @s65.this <{hierarchical_name = "m.Implicit::this", is_compiler_generated, is_const, name = "this", node_id = 126 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s43.Implicit>}> {
          }
        }
        talos.sv.symbol.subroutine @s57.f <{hierarchical_name = "m.f", name = "f", node_id = 94 : i64, return_variable_path = "m.f.f", return_variable_symbol = @s1.$root::@s3.m::@s4.m::@s57.f::@s59.f, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.integral<1, false, false, 0 : 0, bit>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 95 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 96 : i64, referenced_path = "m.f.e", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s57.f::@s60.e}> {
            }
            talos.sv.statement.variable_declaration <{node_id = 97 : i64, referenced_path = "m.f.i", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s57.f::@s61.i}> {
            }
            talos.sv.statement.expression_statement <{node_id = 98 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 99 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s27.Explicit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 100 : i64, referenced_path = "m.f.e", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s57.f::@s60.e, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s27.Explicit>}> attributes {is_signed = false} {
                }
                talos.sv.expression.new_class <{is_super_class = false, node_id = 101 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s27.Explicit>}> attributes {is_signed = false} {
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "new", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 102 : i64, referenced_path = "m.Explicit::new", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s27.Explicit::@s29.new, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 103 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 104 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s43.Implicit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 105 : i64, referenced_path = "m.f.i", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s57.f::@s61.i, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s43.Implicit>}> attributes {is_signed = false} {
                }
                talos.sv.expression.new_class <{is_super_class = false, node_id = 106 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s43.Implicit>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.return <{node_id = 107 : i64}> {
              talos.sv.expression.binary_op <{node_id = 108 : i64, operator_kind = 20 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.binary_op <{node_id = 109 : i64, operator_kind = 20 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 110 : i64, referenced_path = "m.Base::x", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s11.x, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false, member_name = "x"} {
                    talos.sv.expression.named_value <{node_id = 111 : i64, referenced_path = "m.f.e", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s57.f::@s60.e, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s27.Explicit>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.member_access <{node_id = 112 : i64, referenced_path = "m.Base::x", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s10.Base::@s11.x, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false, member_name = "x"} {
                    talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "m.f.i", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s57.f::@s61.i, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s43.Implicit>}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "m.f.d", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s57.f::@s58.d, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s58.d <{direction = 0 : i32, hierarchical_name = "m.f.d", name = "d", node_id = 115 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
          talos.sv.symbol.variable @s59.f <{hierarchical_name = "m.f.f", is_compiler_generated, name = "f", node_id = 116 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
          talos.sv.symbol.variable @s60.e <{hierarchical_name = "m.f.e", name = "e", node_id = 117 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s27.Explicit>}> {
          }
          talos.sv.symbol.variable @s61.i <{hierarchical_name = "m.f.i", name = "i", node_id = 118 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s43.Implicit>}> {
          }
        }
        talos.sv.symbol.procedural_block @s62 <{hierarchical_name = "m", node_id = 119 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 120 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 121 : i64, referenced_path = "m.f", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s57.f, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "m.dummy", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s7.dummy, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.empty <{node_id = 123 : i64}> {
            }
          }
        }
      }
    }
  }
}

