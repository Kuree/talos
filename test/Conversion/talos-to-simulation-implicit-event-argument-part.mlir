// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// typedef struct { int a[2]; } S;
// class C; int f;
//   function void g(const ref int y); endfunction
//   task t(ref S x); @* f = x.a[1]; endtask
//   task u(ref int x); @* g(x); endtask
// endclass
// module top; C p; S i; initial begin p.t(i); p.u(i.a[0]); end endmodule
// IEEE 1800-2023 9.4.2.2, 13.5.2: @* waits for a ref argument also where the
// statement selects an element of it or passes it on.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[S:[a-z0-9]+]]: !simulation.argument_ref<!simulation.unpacked_struct<
// CHECK: simulation.observer.bind @unit_1.$changed_argument values(%[[S]], %{{.+}}, %[[S]] {{.*}} captures 2
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.argument_ref<i32>
// CHECK: simulation.observer.bind @unit_2.$changed_argument values(%[[X]], %[[X]] {{.*}} captures 1
// CHECK: simulation.suspend.observe

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.type_alias @s3.S <{hierarchical_name = "S", name = "S", node_id = 3 : i64, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !int>}]>}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.S], path = array<i64>}]} {}
      talos.sv.type.class_type @s4.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 4 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s4.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s4.C::@s34.this}> {
        talos.sv.symbol.class_property @s5.f <{hierarchical_name = "C::f", name = "f", node_id = 5 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @s6.g <{hierarchical_name = "C::g", name = "g", node_id = 6 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "C::g.this", this_variable_symbol = @s1.$root::@s2::@s4.C::@s6.g::@s8.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 7 : i64}> {}
          talos.sv.symbol.formal_argument @s7.y <{direction = 3 : i32, hierarchical_name = "C::g.y", is_const, name = "y", node_id = 8 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s8.this <{hierarchical_name = "C::g.this", is_compiler_generated, is_const, name = "this", node_id = 9 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s4.C>}> {}
        }
        talos.sv.symbol.subroutine @s9.t <{hierarchical_name = "C::t", name = "t", node_id = 10 : i64, semantic_type = !talos.subroutine<(!talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !int>}]>) -> (), true>, subroutine_kind = 1 : i32, this_variable_path = "C::t.this", this_variable_symbol = @s1.$root::@s2::@s4.C::@s9.t::@s11.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 11 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 12 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "C::f", referenced_symbol = @s1.$root::@s2::@s4.C::@s5.f, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.element_select <{node_id = 16 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 17 : i64, referenced_path = ".a", referenced_symbol = @s1.$root::@s2::@s32::@s33.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !int>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "C::t.x", referenced_symbol = @s1.$root::@s2::@s4.C::@s9.t::@s10.x, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !int>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.S], path = array<i64>}]} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s10.x <{direction = 3 : i32, hierarchical_name = "C::t.x", name = "x", node_id = 20 : i64, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !int>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.S], path = array<i64>}]} {}
          talos.sv.symbol.variable @s11.this <{hierarchical_name = "C::t.this", is_compiler_generated, is_const, name = "this", node_id = 21 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s4.C>}> {}
        }
        talos.sv.symbol.subroutine @s12.u <{hierarchical_name = "C::u", name = "u", node_id = 22 : i64, semantic_type = !talos.subroutine<(!int) -> (), true>, subroutine_kind = 1 : i32, this_variable_path = "C::u.this", this_variable_symbol = @s1.$root::@s2::@s4.C::@s12.u::@s14.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 23 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 24 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 25 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 26 : i64, referenced_path = "C::g", referenced_symbol = @s1.$root::@s2::@s4.C::@s6.g, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "C::u.x", referenced_symbol = @s1.$root::@s2::@s4.C::@s12.u::@s13.x, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s13.x <{direction = 3 : i32, hierarchical_name = "C::u.x", name = "x", node_id = 28 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s14.this <{hierarchical_name = "C::u.this", is_compiler_generated, is_const, name = "this", node_id = 29 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s4.C>}> {}
        }
        talos.sv.symbol.subroutine @s15.randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 30 : i64, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 31 : i64}> {}
        }
        talos.sv.symbol.subroutine @s16.pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 32 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 33 : i64}> {}
        }
        talos.sv.symbol.subroutine @s17.post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 34 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 35 : i64}> {}
        }
        talos.sv.symbol.subroutine @s18.get_randstate <{hierarchical_name = "C::get_randstate", is_builtin, name = "get_randstate", node_id = 36 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 37 : i64}> {}
        }
        talos.sv.symbol.subroutine @s19.set_randstate <{hierarchical_name = "C::set_randstate", is_builtin, name = "set_randstate", node_id = 38 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 39 : i64}> {}
          talos.sv.symbol.formal_argument @s20.state <{direction = 0 : i32, hierarchical_name = "C::set_randstate.state", name = "state", node_id = 40 : i64, semantic_type = !talos.string}> {}
        }
        talos.sv.symbol.subroutine @s21.srandom <{hierarchical_name = "C::srandom", is_builtin, name = "srandom", node_id = 41 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 42 : i64}> {}
          talos.sv.symbol.formal_argument @s22.seed <{direction = 0 : i32, hierarchical_name = "C::srandom.seed", name = "seed", node_id = 43 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s23.rand_mode <{hierarchical_name = "C::rand_mode", is_builtin, name = "rand_mode", node_id = 44 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 45 : i64}> {}
          talos.sv.symbol.formal_argument @s24.on_ff <{direction = 0 : i32, hierarchical_name = "C::rand_mode.on_ff", name = "on_ff", node_id = 46 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        }
        talos.sv.symbol.subroutine @s25.constraint_mode <{hierarchical_name = "C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 47 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 48 : i64}> {}
          talos.sv.symbol.formal_argument @s26.on_ff <{direction = 0 : i32, hierarchical_name = "C::constraint_mode.on_ff", name = "on_ff", node_id = 49 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        }
        talos.sv.symbol.variable @s34.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 70 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s4.C>}> {}
      }
      talos.sv.type.unpacked_struct_type @s32 <{hierarchical_name = "$unit", node_id = 68 : i64, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !int>}]>}> {
        talos.sv.symbol.field @s33.a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".a", name = "a", node_id = 69 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !int>}> {}
      }
    }
    talos.sv.symbol.instance @s27.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 50 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s28.top <{hierarchical_name = "top", name = "top", node_id = 51 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s29.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 52 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s4.C>}> {}
        talos.sv.symbol.variable @s30.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 53 : i64, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !int>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.S], path = array<i64>}]} {}
        talos.sv.symbol.procedural_block @s31 <{hierarchical_name = "top", node_id = 54 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 55 : i64}> {
            talos.sv.statement.list <{node_id = 56 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 57 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "t", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 58 : i64, referenced_path = "C::t", referenced_symbol = @s1.$root::@s2::@s4.C::@s9.t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s27.top::@s28.top::@s29.p, semantic_type = !talos.class_handle<@s1.$root::@s2::@s4.C>}> attributes {is_signed = false} {}
                  talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s27.top::@s28.top::@s30.i, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !int>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.S], path = array<i64>}]} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 61 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "u", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 62 : i64, referenced_path = "C::u", referenced_symbol = @s1.$root::@s2::@s4.C::@s12.u, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s27.top::@s28.top::@s29.p, semantic_type = !talos.class_handle<@s1.$root::@s2::@s4.C>}> attributes {is_signed = false} {}
                  talos.sv.expression.element_select <{node_id = 64 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.member_access <{node_id = 65 : i64, referenced_path = ".a", referenced_symbol = @s1.$root::@s2::@s32::@s33.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !int>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 0 : i64} {
                      talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s27.top::@s28.top::@s30.i, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !int>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.S], path = array<i64>}]} {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 67 : i64, semantic_type = !int}> attributes {is_signed = true} {}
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
